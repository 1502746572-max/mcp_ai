set(srcs
    "main.c"
    "./button/xiaozhi_button.c"
    "./internet/xiaozhi_wifi.c"
    "./display/xiaozhi_display.c"
    "./display/xiaozhi_lcd.c"
    "./internet/xiaozhi_active.c"
    "./audio/xiaozhi_hard_codec.c"
    "./audio/xiaozhi_sr.c"
    "./audio/xiaozhi_opus_encoder.c"
    "./audio/xiaozhi_opus_decoder.c"
    "./internet/xiaozhi_ws.c"
    "./cam/xiaozhi_cam.c"
    "./http/http.c"
)

set(incs
    "."
    "./button"
    "./internet"
    "./display"
    "./common"
    "./audio"
    "./pre_data"
    "./cam"
    "./http"
)

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS ${incs}
    REQUIRES wifi_provisioning esp_wifi nvs_flash bt esp_netif lvgl esp_lvgl_port esp_http_client mbedtls json app_update esp-tls esp32-camera esp_new_jpeg esp_http_server
    EMBED_FILES "cam/image.png"
)