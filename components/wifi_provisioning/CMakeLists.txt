idf_component_register(SRCS "wifi_provisioning.c"
                    INCLUDE_DIRS "include"
                    REQUIRES esp_http_server nvs_flash esp_wifi esp_netif)
