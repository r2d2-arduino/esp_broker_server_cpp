// main/BrokerSubscribe.h
#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <time.h>
#include "BrokerController.h"

// One active push subscription held by a connected TCP client
struct Subscriber {
    int sock;
    std::string ip;
    std::string device; // "*" matches all devices
    std::string sensor; // "*" matches all sensors of the device
    time_t connected_at = 0;
};

// Push-notification manager: keeps long-lived "sub" connections, sends the
// current value snapshot on subscribe and "upd/..." messages on every publish.
class BrokerSubscribe {
private:
    BrokerController& controller;
    std::mutex& controller_mutex;
    const std::atomic<bool>& is_running;

    std::vector<Subscriber> subscribers;
    mutable std::mutex sub_mutex;

    static bool send_all(int sock, const std::string& data);
    static std::string get_peer_ip(int sock);
    void enable_keepalive(int sock);
    void register_subscriber(int client_sock, const std::string& client_ip, const std::string& path);
    void remove_subscriber(int client_sock);

public:
    BrokerSubscribe(BrokerController& ctrl,
                    std::mutex& ctrl_mutex,
                    const std::atomic<bool>& running_flag);

    static bool is_subscribe_cmd(const std::string& path);

    // Serve a subscription connection until the client disconnects
    void handle_client(int client_sock, const std::string& client_ip, const std::string& first_cmd);
    void handle_client(int client_sock, const std::string& first_cmd);

    // Push a new value to every matching subscriber (once per socket)
    void notify(const std::string& device, const std::string& sensor, const std::string& value);

    std::vector<Subscriber> get_subscribers() const;
};
