idf_component_register(SRCS "main.c" "pendrive.c" "disco.c" "dados.c" "atualiza.c" INCLUDE_DIRS "."
                       REQUIRES driver esp_adc esp_timer nvs_flash usb esp_driver_tsens spi_flash esp_partition
                                app_update esp_app_format bootloader_support esp_wifi esp_netif esp_event esp_http_server
                                esp_https_ota esp_http_client mbedtls)
idf_component_get_property(tusb espressif__tinyusb COMPONENT_LIB)
target_include_directories(${tusb} PUBLIC ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(${COMPONENT_LIB} PRIVATE ${tusb})
