idf_component_register(
    SRCS
        "main.cpp"
        "BrokerController.cpp"
        "BrokerTimer.cpp"
        "BrokerStat.cpp"
        "BrokerServer.cpp"
        "BrokerConf.cpp"
        "BrokerView.cpp"
        "BrokerMigration.cpp"
        "BrokerLog.cpp"
        "BrokerSubscribe.cpp"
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
        joltwallet__littlefs
)

spiffs_create_partition_image(web ../web FLASH_IN_PROJECT)
spiffs_create_partition_image(migration ../migration FLASH_IN_PROJECT)