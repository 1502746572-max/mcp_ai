#include "internet/xiaozhi_ws.h"

#include "esp_websocket_client.h"
#include "common/common.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "cJSON.h"
#include "display/xiaozhi_display.h"
#define TAG "xiaozhi_ws"

char *hello_json_str =
#include "pre_data/xiaozhi_hello.txt"
    ;
char *detect_json_str =
#include "pre_data/xiaozhi_detect.txt"
    ;

char *start_listen_json_str =
#include "pre_data/xiaozhi_start_listen.txt"
    ;

char *stop_listen_json_str =
#include "pre_data/xiaozhi_stop_listen.txt"
    ;

char *abort_json_str =
#include "pre_data/xiaozhi_abort.txt"
    ;

char *iot_desc_json_str =
#include "pre_data/xiaozhi_iot_desc.txt"
    ;

char *iot_state_json_str =
#include "pre_data/xiaozhi_iot_state.txt"
    ;

esp_websocket_client_handle_t ws_client;
static void websocket_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    esp_websocket_event_data_t *data = (esp_websocket_event_data_t *)event_data;
    switch (event_id)
    {
    case WEBSOCKET_EVENT_BEGIN:
        ESP_LOGI(TAG, "WEBSOCKET_EVENT_BEGIN");
        break;
    case WEBSOCKET_EVENT_CONNECTED:
        // 给标志位置位
        xEventGroupSetBits(xiaozhi_handle.event_group_h, XIAOZHI_EVENT_WS_CONNECTED);
        ESP_LOGI(TAG, "WEBSOCKET_EVENT_CONNECTED");
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "WEBSOCKET_EVENT_DISCONNECTED");
        break;
    case WEBSOCKET_EVENT_DATA:
        ESP_LOGI(TAG, "WEBSOCKET_EVENT_DATA");
        ESP_LOGI(TAG, "Received opcode=%d", data->op_code);
        // 文本帧(这里面有服务器返回的字幕、表情等信息)
        if (data->op_code == 0x01)
        {
            ESP_LOGI(TAG, "Received text: %.*s", data->data_len, data->data_ptr);
            // 处理文本数据
            xiaozhi_handle.ws_textframe_process(data->data_ptr, data->data_len);
        }
        // 二进制帧(这里面有服务器的音频数据)
        if (data->op_code == 0x02)
        {
            ESP_LOGI(TAG, "Received binary frame");
            xiaozhi_handle.ws_binaryframe_process(data->data_ptr, data->data_len);
        }
        break;
    case WEBSOCKET_EVENT_ERROR:
        ESP_LOGI(TAG, "WEBSOCKET_EVENT_ERROR");
        xiaozhi_handle.current_state = XIAOZHI_STATUS_IDLE;
        xiaozhi_handle.wake_flag = false;
        break;
    case WEBSOCKET_EVENT_FINISH:
        ESP_LOGI(TAG, "WEBSOCKET_EVENT_FINISH");
        xiaozhi_handle.current_state = XIAOZHI_STATUS_IDLE;
        xiaozhi_handle.wake_flag = false;
        break;
    }
}
void xiaozhi_ws_init(void)
{
    esp_websocket_client_config_t websocket_cfg = {};
    websocket_cfg.uri = xiaozhi_handle.websocket_url;
    // 1. 跟wss相关
    websocket_cfg.transport = WEBSOCKET_TRANSPORT_OVER_SSL;
    websocket_cfg.crt_bundle_attach = esp_crt_bundle_attach;
    // 1秒重连
    websocket_cfg.reconnect_timeout_ms = 3000;
    websocket_cfg.network_timeout_ms = 10000;

    // 完成配置后直接初始化
    ws_client = esp_websocket_client_init(&websocket_cfg);

    // 根据websocket_token的实际长度分配刚好够用的堆空间 然后在这个空间中生成目标字符串
    uint32_t auth_header_str_len = strlen("Bearer ") + strlen(xiaozhi_handle.websocket_token);
    char *auth_header_str = heap_caps_malloc(auth_header_str_len + 1, MALLOC_CAP_SPIRAM);
    auth_header_str[auth_header_str_len] = '\0';
    sprintf(auth_header_str, "Bearer %s", xiaozhi_handle.websocket_token);

    esp_websocket_client_append_header(ws_client, "Authorization", auth_header_str);
    esp_websocket_client_append_header(ws_client, "Protocol-Version", "1");
    esp_websocket_client_append_header(ws_client, "Device-Id", xiaozhi_handle.mac_str);
    esp_websocket_client_append_header(ws_client, "Client-Id", xiaozhi_handle.uuid);

    // 注册事件回调
    esp_websocket_register_events(ws_client, WEBSOCKET_EVENT_ANY, websocket_event_handler, (void *)ws_client);
}

bool xiaozhi_ws_open_channel(void)
{
    // 如果已经连接上了 就直接返回true
    if (esp_websocket_client_is_connected(ws_client))
    {
        return true;
    }
    else
    {
        // 如果没有连上就尝试调用start进行连接
        esp_websocket_client_start(ws_client);
        // 等待一个事件标志位
        EventBits_t bits = xEventGroupWaitBits(xiaozhi_handle.event_group_h, XIAOZHI_EVENT_WS_CONNECTED, pdTRUE, pdFALSE, 10000 / portTICK_PERIOD_MS);
        if (!(bits & XIAOZHI_EVENT_WS_CONNECTED))
        {
            // 超时了 没有在5秒内等到 WS_CONNECTED
            xiaozhi_display_text("woc 网不好");
            xiaozhi_display_emoji("crying");
            return false;
        }
        // 如果能走到这一步 说明5秒内连到了websocket服务器
        return true;
    }
}

void xiaozhi_ws_send_txt(char *data)
{
    esp_websocket_client_send_text(ws_client, data, strlen(data), 2000);
}

void xiaozhi_ws_send_binary(char *data, size_t len)
{
    esp_websocket_client_send_bin(ws_client, data, len, 2000);
}

void xiaozhi_ws_send_hello(void)
{
    xiaozhi_ws_send_txt(hello_json_str);
}

void xiaozhi_ws_send_detect(void)
{
    xiaozhi_ws_send_txt(detect_json_str);
}

void xiaozhi_ws_send_start_listen(void)
{
    xiaozhi_ws_send_txt(start_listen_json_str);
}

void xiaozhi_ws_send_stop_listen(void)
{
    xiaozhi_ws_send_txt(stop_listen_json_str);
}

void xiaozhi_ws_send_abort(void)
{
    xiaozhi_ws_send_txt(abort_json_str);
}

void xiaozhi_ws_send_iot_desc(void)
{
    xiaozhi_ws_send_txt(iot_desc_json_str);
}

void xiaozhi_ws_send_iot_state(void)
{
    xiaozhi_ws_send_txt(iot_state_json_str);
}