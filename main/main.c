#include <stdio.h>
#include "esp_heap_caps.h"
#include "driver/i2c_master.h"
#include "button/xiaozhi_button.h"
#include "internet/xiaozhi_wifi.h"
#include "display/xiaozhi_display.h"
#include "esp_log.h"
#include "internet/xiaozhi_active.h"
#include "common/common.h"
#include "audio/xiaozhi_sr.h"
#include "audio/xiaozhi_opus_encoder.h"
#include "audio/xiaozhi_opus_decoder.h"
#include "internet/xiaozhi_ws.h"
#include "cam/xiaozhi_cam.h"
#include "http/http.h"
#include "display/xiaozhi_lcd.h"
#include "audio/xiaozhi_hard_codec.h"

#define TAG "main"

extern i2c_master_bus_handle_t i2c0_bus_handle;

xiaozhi_handle_t xiaozhi_handle;

// ==========================================
// 1. 核心业务回调函数 (之前被你误删的)
// ==========================================
void ws_connect_task(void *arg)
{
    bool connected = xiaozhi_ws_open_channel();
    if (connected)
    {
        xiaozhi_ws_send_hello();
        xiaozhi_ws_send_iot_desc();
        xiaozhi_ws_send_iot_state();

        // 等到服务器回hello
        EventBits_t bits = xEventGroupWaitBits(xiaozhi_handle.event_group_h, XIAOZHI_EVENT_RECEIVE_HELLO, true, true, 6000);
        if (bits & XIAOZHI_EVENT_RECEIVE_HELLO)
        {
            xiaozhi_ws_send_detect();
        }
        else
        {
            xiaozhi_display_text("服务器没礼貌呢?");
        }
    }

    // 任务执行完毕，自我销毁
    vTaskDelete(NULL);
}
void wake_cb(void)
{
    if (xiaozhi_handle.current_state == XIAOZHI_STATUS_IDLE)
    {
        ESP_LOGI(TAG, "检测到唤醒，创建网络连接任务...");
        // 👈 核心修改：创建独立任务去连网，让音频任务立刻返回！
        xTaskCreate(ws_connect_task, "ws_conn", 4096, NULL, 4, NULL);
    }
    else if (xiaozhi_handle.current_state == XIAOZHI_STATUS_SPEAKING)
    {
        xiaozhi_ws_send_abort();
    }
}

void ws_textframe_process(char *data, int data_len)
{
    cJSON *root = cJSON_ParseWithLength(data, data_len);
    if (root == NULL)
        return;

    cJSON *type = cJSON_GetObjectItem(root, "type");
    if (type == NULL)
    {
        cJSON_Delete(root);
        return;
    }

    if (strcmp(type->valuestring, "hello") == 0)
    {
        xEventGroupSetBits(xiaozhi_handle.event_group_h, XIAOZHI_EVENT_RECEIVE_HELLO);
    }

    if (strcmp(type->valuestring, "tts") == 0)
    {
        cJSON *tts_state = cJSON_GetObjectItem(root, "state");
        if (strcmp(tts_state->valuestring, "sentence_start") == 0)
        {
            cJSON *text = cJSON_GetObjectItem(root, "text");
            xiaozhi_display_text(text->valuestring);
        }
        if (strcmp(tts_state->valuestring, "start") == 0)
        {
            xiaozhi_handle.current_state = XIAOZHI_STATUS_SPEAKING;
        }
        if (strcmp(tts_state->valuestring, "stop") == 0)
        {
            xiaozhi_handle.current_state = XIAOZHI_STATUS_IDLE;
        }
    }

    if (strcmp(type->valuestring, "llm") == 0)
    {
        cJSON *emotion = cJSON_GetObjectItem(root, "emotion");
        xiaozhi_display_emoji(emotion->valuestring);
    }

    cJSON_Delete(root);
}

void ws_binaryframe_process(char *data, int data_len)
{
    xRingbufferSend(xiaozhi_handle.decoder_in_ring_h, data, data_len, portMAX_DELAY);
}

void ws_send_audio_task(void *arg)
{
    while (1)
    {
        size_t data_size = 0;
        void *data = xRingbufferReceive(xiaozhi_handle.encoder_out_ring_h, &data_size, portMAX_DELAY);
        if (xiaozhi_handle.current_state == XIAOZHI_STATUS_LISTENING && data_size > 0)
        {
            xiaozhi_ws_send_binary(data, data_size);
        }
        vRingbufferReturnItem(xiaozhi_handle.encoder_out_ring_h, data);
    }
}

void vad_changed_cb(void)
{
    if (xiaozhi_handle.current_vad_state == VAD_SPEECH)
    {
        if (xiaozhi_handle.current_state == XIAOZHI_STATUS_IDLE)
        {
            xiaozhi_handle.current_state = XIAOZHI_STATUS_LISTENING;
            xiaozhi_ws_send_start_listen();
        }
    }
    else if (xiaozhi_handle.current_vad_state == VAD_SILENCE)
    {
        if (xiaozhi_handle.current_state != XIAOZHI_STATUS_SPEAKING)
        {
            xiaozhi_handle.current_state = XIAOZHI_STATUS_IDLE;
            xiaozhi_ws_send_stop_listen();
        }
    }
}

void button_cb(void *button_handle, void *user_data)
{
    uint8_t event = (uint8_t)user_data;
    if (event == 1)
    {
        ESP_LOGI("button", "front button single click");
        if (xiaozhi_handle.active_flag == false)
        {
            esp_restart();
        }
        else
        {
            // 已激活: 用这个按键开关摄像头预览(如果你需要的话)
            if (xiaozhi_cam_is_ready())
            {
                if (xiaozhi_cam_is_previewing())
                {
                    xiaozhi_cam_stop_preview();
                    xiaozhi_display_camera_show(false);
                }
                else
                {
                    xiaozhi_display_camera_show(true);
                    xiaozhi_cam_start_preview();
                }
            }
        }
    }

    if (event == 2)
    {
        ESP_LOGI("button", "back button single click");
    }

    if (event == 3)
    {
        ESP_LOGI("button", "back button long press start");
        xiaozhi_wifi_reset();
    }
}

void xiaozhi_create_all_ringnuffers()
{
    xiaozhi_handle.sr2encoder_ringbuffer_handle = xRingbufferCreateWithCaps(8 * 1024, RINGBUF_TYPE_BYTEBUF, MALLOC_CAP_SPIRAM);
    xiaozhi_handle.encoder_out_ring_h = xRingbufferCreateWithCaps(16 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
    xiaozhi_handle.decoder_in_ring_h = xRingbufferCreateWithCaps(16 * 1024, RINGBUF_TYPE_NOSPLIT, MALLOC_CAP_SPIRAM);
}

// ==========================================
// 2. 主函数
// ==========================================
void app_main(void)
{
    // 基础初始化
    xiaozhi_create_all_ringnuffers();
    xiaozhi_handle.event_group_h = xEventGroupCreate();
    xiaozhi_handle.wake_callback = wake_cb;
    xiaozhi_handle.ws_textframe_process = ws_textframe_process;
    xiaozhi_handle.ws_binaryframe_process = ws_binaryframe_process;
    xiaozhi_handle.vad_changed_callback = vad_changed_cb;

    // 屏幕与 WiFi
    xiaozhi_display_init();
    xiaozhi_wifi_init();

    // 按键
    xiaozhi_button_init();
    xiaozhi_button_front_register_cb(BUTTON_SINGLE_CLICK, button_cb, (void *)1);
    xiaozhi_button_back_register_cb(BUTTON_SINGLE_CLICK, button_cb, (void *)2);
    xiaozhi_button_back_register_cb(BUTTON_LONG_PRESS_START, button_cb, (void *)3);

    xiaozhi_display_delete_qrcode();

    // 激活校验
    xiaozhi_active_request();
    if (xiaozhi_handle.active_flag == false)
    {
        char *temp_buffer = (char *)calloc(60, 1);
        if (xiaozhi_handle.active_code != NULL)
        {
            sprintf(temp_buffer, "请到官网控制台激活设备\n 激活码: %s", xiaozhi_handle.active_code);
        }
        else
        {
            sprintf(temp_buffer, "请重启设备重试");
        }
        xiaozhi_display_text(temp_buffer);
        free(temp_buffer);
        xiaozhi_display_tip("激活后单击sw2按键");
    }

    // 音频与硬件初始化
    xiaozhi_handle.current_state = XIAOZHI_STATUS_IDLE;
    xiaozhi_sr_init();
    xiaozhi_cam_init();
    xiaozhi_display_camera_init();

    // 启动本地 HTTP 服务器 (供 Python 抓图)
    start_camera_web_server();

    // 音视频通信
    xiaozhi_opus_encoder_init();
    xiaozhi_opus_decoder_init();
    xTaskCreatePinnedToCoreWithCaps(ws_send_audio_task, "ws_send_audio_task", 4096, NULL, 6, NULL, 1, MALLOC_CAP_SPIRAM);

    xiaozhi_ws_init();
}