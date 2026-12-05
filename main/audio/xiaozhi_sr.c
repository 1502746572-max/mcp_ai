#include "xiaozhi_sr.h"

#include "esp_afe_sr_models.h"
#include "esp_afe_sr_iface.h"
#include "audio/xiaozhi_hard_codec.h"
#include "esp_log.h"
#include "common/common.h"

#define TAG "xiaozhi_sr"

static const esp_afe_sr_iface_t *afe_handle = NULL;
esp_afe_sr_data_t *afe_data = NULL;

/*void xiaozhi_vad_cb_test(void)
{
    ESP_LOGI(TAG, "%s", xiaozhi_handle.current_vad_state == VAD_SPEECH ? "speech" : "no");
}
*/
void xiaozhi_sr_init()
{
    // xiaozhi_handle.vad_changed_callback = xiaozhi_vad_cb_test;
    //  初始化硬件编解码器
    xiaozhi_hard_codec_init();
    // 初始化模型
    srmodel_list_t *models = esp_srmodel_init("model");
    // 初始化配置
    afe_config_t *afe_config = afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_HIGH_PERF);

    afe_config->aec_init = false;
    afe_config->se_init = false;
    afe_config->ns_init = false;

    afe_config->vad_min_noise_ms = 500;
    afe_config->vad_min_speech_ms = 256;
    afe_config->vad_mode = VAD_MODE_1;

    afe_config->wakenet_init = true;
    afe_config->wakenet_mode = DET_MODE_90;
    afe_config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    // 获取afe接口
    afe_handle = esp_afe_handle_from_config(afe_config);
    // 创建实例
    afe_data = afe_handle->create_from_config(afe_config);

    xTaskCreatePinnedToCoreWithCaps(xiaozhi_feed_Task, "feed_Task", 1024 * 8, NULL, 8, NULL, 0, MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCoreWithCaps(xiaozhi_get_Task, "get_Task", 1024 * 8, NULL, 7, NULL, 0, MALLOC_CAP_SPIRAM);
}

void xiaozhi_feed_Task(void *arg)
{
    // esp_afe_sr_data_t *afe_data = arg;
    //  获取音频块大小和通道数
    int audio_chunksize = afe_handle->get_feed_chunksize(afe_data);
    int nch = afe_handle->get_feed_channel_num(afe_data);

    // 分配音频缓冲区
    int16_t *feed_buffer = malloc(audio_chunksize * sizeof(int16_t) * nch);

    while (1)
    {
        // 从硬件编解码器获取音频数据
        xiaozhi_hard_codec_record((uint8_t *)feed_buffer, audio_chunksize * sizeof(int16_t) * nch);

        // 喂给声学前端
        afe_handle->feed(afe_data, feed_buffer);
    }
}

void xiaozhi_get_Task(void *arg)
{
    while (1)
    {
        // 获取结果
        afe_fetch_result_t *result = afe_handle->fetch(afe_data);
        // 处理后的数据
        int16_t *processed_audio = result->data;
        //// 是否有人声
        vad_state_t vad_state = result->vad_state;
        // 唤醒词
        wakenet_state_t wakeup_state = result->wakeup_state;

        // ESP_LOGI(TAG, "sr输出数据的大小:%d", result->data_size);
        if (wakeup_state == WAKENET_DETECTED)
        {
            ESP_LOGI(TAG, "检测到唤醒词!");
            xiaozhi_handle.current_vad_state = VAD_SILENCE;
            xiaozhi_handle.last_vad_state = VAD_SILENCE;
            xiaozhi_handle.wake_flag = true;
            // 回调
            if (xiaozhi_handle.wake_callback != NULL)
            {
                xiaozhi_handle.wake_callback();
            }
        }

        if (xiaozhi_handle.wake_flag == true)
        {
            xiaozhi_handle.current_vad_state = vad_state;
            if (xiaozhi_handle.current_vad_state != xiaozhi_handle.last_vad_state)
            {

                if (xiaozhi_handle.vad_changed_callback != NULL)
                {
                    xiaozhi_handle.vad_changed_callback();
                }
            }
            xiaozhi_handle.last_vad_state = xiaozhi_handle.current_vad_state;
        }
        if (xiaozhi_handle.wake_flag == true && vad_state == VAD_SPEECH)
        {
            if (result->vad_cache_size > 0) /////!!!!!!会吞字，5.7
            {
                int16_t *vad_cache = result->vad_cache;
                xRingbufferSend(xiaozhi_handle.sr2encoder_ringbuffer_handle, processed_audio, result->vad_cache_size, portMAX_DELAY);
            }
            xRingbufferSend(xiaozhi_handle.sr2encoder_ringbuffer_handle, processed_audio, result->data_size, portMAX_DELAY);
        }
    }
}