set(small "${CMAKE_CURRENT_LIST_DIR}/../../screen")  # the small screens' firmware: its multicore parts are compiled in here too (shared.hpp)
file(GLOB webp "${small}/lib/webp/src/*/*.c")
set(shared "${small}/src/machines.cpp" "${small}/src/listfiles.cpp" "${small}/src/multisync.cpp" "${small}/src/play.cpp")
# the private Acorn logo where this PC has one (logos/make_logos.py), else the public one
set(acorn "${CMAKE_CURRENT_LIST_DIR}/../logos/acorn.565")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../logos/own/acorn.565")
  set(acorn "${CMAKE_CURRENT_LIST_DIR}/../logos/own/acorn.565")
endif()
idf_component_register(SRCS "main.cpp" "board.c" "lvgl_port.c" "net.cpp" "pico.c" "sd.c" "ble.c" "shared.cpp" "newsystem.cpp"
                            "catalog.cpp" "picocmd.cpp" "images.cpp" "ui.cpp" "picofetch.cpp" "picofavs.cpp" "diag.c" "upload.cpp" "akeys.cpp" "libsync.cpp" "ftpget.cpp"
                            ${shared} ${webp}
                       INCLUDE_DIRS "."
                       PRIV_INCLUDE_DIRS "arduino" "${small}/lib/webp" "${small}/lib/webp/src"
                       EMBED_FILES "${CMAKE_CURRENT_LIST_DIR}/../logos/amiga.565" "${acorn}" "${CMAKE_CURRENT_LIST_DIR}/../logos/c64.565"
                       REQUIRES esp_lcd esp_lcd_jd9365 esp_lcd_touch_gsl3680 esp_driver_i2c esp_driver_gpio
                                esp_driver_ledc esp_hw_support esp_timer esp_psram lvgl__lvgl
                                esp_wifi esp_netif esp_event nvs_flash esp_hosted espressif__mdns lwip
                                fatfs sdmmc esp_driver_sdmmc bblanchon__arduinojson bt esp_driver_jpeg esp_driver_ppa esp_mm esp_http_server mbedtls esp_rom)
target_compile_definitions(${COMPONENT_LIB} PRIVATE SCREEN10=1 PICO_BLE_LINK=0 ARDUINOJSON_ENABLE_ARDUINO_STRING=1)
set_source_files_properties(${webp} PROPERTIES COMPILE_OPTIONS "-DWEBP_SWAP_16BIT_CSP=1;-w")
