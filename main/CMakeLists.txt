idf_component_register(
    SRCS
        "main.cpp"
        "BrokerController.cpp"
        "BrokerTimer.cpp"
        "BrokerStat.cpp"
        "BrokerServer.cpp"
        "BrokerConf.cpp"
        "BrokerView.cpp"
    INCLUDE_DIRS
        "."      
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        lwip
        esp_http_client
        json
        spiffs
)

spiffs_create_partition_image(web ../spiffs_web FLASH_IN_PROJECT)