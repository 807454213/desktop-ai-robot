idf_component_register(SRCS
    core/wire.cpp core/motion.cpp core/control.cpp core/playback.cpp core/session.cpp core/secure.cpp
    core/display.cpp core/node.cpp core/channel.cpp
    main.cpp board/io.cpp board/panel.cpp board/storage.cpp board/sensors.cpp board/network.cpp
    INCLUDE_DIRS "."
    PRIV_REQUIRES app_update bootloader_support esp_adc esp_driver_gpio esp_driver_i2c esp_driver_i2s
        esp_driver_ledc esp_driver_gptimer esp_driver_spi esp_event esp_lcd esp_netif esp_psram esp_timer
        esp_wifi lwip mbedtls nvs_flash esp_hw_support esp_tinyusb esp32-camera)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror=return-type)
