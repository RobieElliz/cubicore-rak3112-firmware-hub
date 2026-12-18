idf_component_register(SRCS "lte_backhaul.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_netif lwip driver esp_event esp_timer nvs_flash)
