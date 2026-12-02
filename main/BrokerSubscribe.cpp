#include "BrokerSubscribe.h"

#include <algorithm>
#include "lwip/sockets.h"
#include "esp_log.h"

static const char* TAG = "BrokerSubscribe";

BrokerSubscribe::BrokerSubscribe(BrokerController& ctrl,
                                 std::mutex& ctrl_mutex,
                                 const std::atomic<bool>& running_flag)
    : controller(ctrl), controller_mutex(ctrl_mutex), is_running(running_flag) {}

bool BrokerSubscribe::is_subscribe_cmd(const std::string& path) {
    return path == "sub" || path.rfind("sub/", 0) == 0;
}

bool BrokerSubscribe::send_all(int sock, const std::string& data) {
    size_t total_sent = 0;
    const char* ptr = data.data();
    size_t len = data.size();

    while (total_sent < len) {
        ssize_t sent = send(sock, ptr + total_sent, len - total_sent, 0);
        if (sent <= 0) {
            return false;
        }
        total_sent += sent;
    }
    return true;
}

void BrokerSubscribe::enable_keepalive(int sock) {
    int keepalive = 1;
    int keepidle  = 15; // Start probing after 15 s of silence
    int keepintvl = 5;  // Interval between probe packets — 5 s
    int keepcnt   = 3;  // Drop the socket after 3 failed probes (~30 s)

    setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPINTVL, &keepintvl, sizeof(keepintvl));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPCNT, &keepcnt, sizeof(keepcnt));

    // Remove the 5-second read timeout so the socket waits for events indefinitely
    struct timeval tv_inf = { .tv_sec = 0, .tv_usec = 0 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv_inf, sizeof(tv_inf));

    // Short send timeout (2 s) so a stalled client cannot slow down the broadcast
    struct timeval tv_snd = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv_snd, sizeof(tv_snd));
}

std::string BrokerSubscribe::get_peer_ip(int sock) {
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (getpeername(sock, (struct sockaddr*)&addr, &len) == 0) {
        char ip_str[16];
        inet_ntoa_r(addr.sin_addr, ip_str, sizeof(ip_str));
        return std::string(ip_str);
    }
    return "unknown";
}

// Register a "sub[/<device>[/<sensor>]]" command and send the current value snapshot
void BrokerSubscribe::register_subscriber(int client_sock, const std::string& client_ip, const std::string& path) {
    // Parse the device/sensor filters, defaulting to "*" (match everything)
    std::string dev_filter = "*";
    std::string sen_filter = "*";

    if (path.size() > 4) {
        std::string sub_part = path.substr(4);
        size_t slash = sub_part.find('/');
        if (slash == std::string::npos) {
            dev_filter = sub_part.empty() ? "*" : sub_part;
        } else {
            dev_filter = sub_part.substr(0, slash);
            std::string s = sub_part.substr(slash + 1);
            if (!s.empty()) sen_filter = s;
        }
    }

    // Add the subscription unless this socket already has an identical one
    {
        std::lock_guard<std::mutex> lock(sub_mutex);
        bool exists = false;
        for (const auto& s : subscribers) {
            if (s.sock == client_sock && s.device == dev_filter && s.sensor == sen_filter) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            subscribers.push_back({client_sock, client_ip, dev_filter, sen_filter, time(nullptr)});
        }
        send_all(client_sock, "sub:ok\n");
    }

    // Snapshot of the current values for the new subscriber
    std::string snapshot;
    {
        std::lock_guard<std::mutex> lock(controller_mutex);
        const auto& list = controller.get_brok_list();
        for (const auto& [dev, sensors] : list) {
            if (dev_filter != "*" && dev_filter != dev) continue;
            for (const auto& [sen, data] : sensors) {
                if (sen_filter != "*" && sen_filter != sen) continue;
                if (!data.value.empty()) {
                    snapshot += "upd/" + dev + "/" + sen + "/" + data.value + "\n";
                }
            }
        }
    }

    if (!snapshot.empty()) {
        std::lock_guard<std::mutex> lock(sub_mutex);
        send_all(client_sock, snapshot);
    }

    ESP_LOGI(TAG, "Client %s (sock=%d) subscribed to [%s/%s]",
             client_ip.c_str(), client_sock, dev_filter.c_str(), sen_filter.c_str());
}

void BrokerSubscribe::remove_subscriber(int client_sock) {
    std::lock_guard<std::mutex> lock(sub_mutex);
    subscribers.erase(
        std::remove_if(subscribers.begin(), subscribers.end(),
                       [client_sock](const Subscriber& s) { return s.sock == client_sock; }),
        subscribers.end());
    ESP_LOGI(TAG, "Client sock=%d unsubscribed", client_sock);
}

void BrokerSubscribe::handle_client(int client_sock, const std::string& first_cmd) {
    handle_client(client_sock, get_peer_ip(client_sock), first_cmd);
}

// Long-lived connection loop: register the first command, then process
// newline-separated commands until the client disconnects or the server stops
void BrokerSubscribe::handle_client(int client_sock, const std::string& client_ip, const std::string& first_cmd) {
    enable_keepalive(client_sock);
    register_subscriber(client_sock, client_ip, first_cmd);

    std::string rx_accum;
    char buf[256];

    while (is_running) {
        ssize_t r = recv(client_sock, buf, sizeof(buf) - 1, 0);
        if (r <= 0) {
            break;
        }
        rx_accum.append(buf, r);

        // Extract and handle every complete line in the receive buffer
        size_t pos;
        while ((pos = rx_accum.find('\n')) != std::string::npos) {
            std::string line = rx_accum.substr(0, pos);
            rx_accum.erase(0, pos + 1);

            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '/')) {
                line.pop_back();
            }
            if (line.empty()) continue;

            if (is_subscribe_cmd(line)) {
                register_subscriber(client_sock, client_ip, line);
            } else {
                std::string resp;
                {
                    std::lock_guard<std::mutex> lock(controller_mutex);
                    resp = controller.parse_broker_request(line);
                }
                std::lock_guard<std::mutex> lock(sub_mutex);
                send_all(client_sock, resp + "\n");
            }
        }
    }

    remove_subscriber(client_sock);
}

std::vector<Subscriber> BrokerSubscribe::get_subscribers() const {
    std::lock_guard<std::mutex> lock(sub_mutex);
    return subscribers;
}

void BrokerSubscribe::notify(const std::string& device, const std::string& sensor, const std::string& value) {
    std::lock_guard<std::mutex> lock(sub_mutex);
    if (subscribers.empty()) return;

    std::string msg = "upd/" + device + "/" + sensor + "/" + value + "\n";

    // Avoid duplicate sends when one socket holds several overlapping subscriptions
    std::vector<int> notified_socks;
    for (const auto& sub : subscribers) {
        bool dev_match = (sub.device == "*" || sub.device == device);
        bool sen_match = (sub.sensor == "*" || sub.sensor == sensor);

        if (dev_match && sen_match) {
            if (std::find(notified_socks.begin(), notified_socks.end(), sub.sock) == notified_socks.end()) {
                send_all(sub.sock, msg);
                notified_socks.push_back(sub.sock);
            }
        }
    }
}
