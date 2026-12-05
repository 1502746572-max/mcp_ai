#include "audio/xiaozhi_opus_encoder.h"
#include "esp_opus_enc.h"
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "freertos/ringbuf.h"
#include <string.h>
#include "common/common.h"
#define TAG "xiaozhi_opus_encoder"
uint8_t *pcm_data_buffer;
uint8_t *opus_data_buffer;
int pcm_input_size = 0;
int opus_output_size = 0;
esp_audio_enc_handle_t encoder = NULL;
void xiaozhi_opus_encoder_init()
{
    esp_opus_enc_config_t opus_cfg = {
        .sample_rate = ESP_AUDIO_SAMPLE_RATE_16K,
        .channel = ESP_AUDIO_MONO,
        .bits_per_sample = ESP_AUDIO_BIT16,
        .bitrate = 32000,
        .frame_duration = ESP_OPUS_ENC_FRAME_DURATION_60_MS,
        .application_mode = ESP_OPUS_ENC_APPLICATION_AUDIO,
        .complexity = 5,
        .enable_fec = false,
        .enable_dtx = false,
        .enable_vbr = false,
    };

    esp_opus_enc_open(&opus_cfg, sizeof(esp_opus_enc_config_t), &encoder);

    esp_opus_enc_get_frame_size(encoder, &pcm_input_size, &opus_output_size);
    ESP_LOGI(TAG, "pcm_input_size: %d, opus_output_size: %d", pcm_input_size, opus_output_size);

    pcm_data_buffer = heap_caps_malloc(pcm_input_size, MALLOC_CAP_SPIRAM);
    opus_data_buffer = heap_caps_malloc(opus_output_size, MALLOC_CAP_SPIRAM);

    xTaskCreatePinnedToCoreWithCaps(xiaozhi_opus_encoder_task, "xiaozhi_opus_encoder_task", 32 * 1024, NULL, 6, NULL, 1, MALLOC_CAP_SPIRAM);
}

void xiaozhi_opus_encoder_task(void *arg)
{
    esp_audio_enc_in_frame_t in_frame = {
        .buffer = pcm_data_buffer,
        .len = pcm_input_size,
    };
    esp_audio_enc_out_frame_t out_frame = {
        .buffer = opus_data_buffer,
        .len = opus_output_size,
    };
    while (1)
    {
        size_t remain_frame_size = pcm_input_size;
        uint8_t *current_buffer_start_position = in_frame.buffer;
        while (remain_frame_size > 0)
        {
            size_t this_time_read_size = 0;
            void *data_pointer = xRingbufferReceiveUpTo(xiaozhi_handle.sr2encoder_ringbuffer_handle, &this_time_read_size, portMAX_DELAY, remain_frame_size);

            memcpy(current_buffer_start_position, data_pointer, this_time_read_size);

            vRingbufferReturnItem(xiaozhi_handle.sr2encoder_ringbuffer_handle, data_pointer);
            current_buffer_start_position += this_time_read_size;
            remain_frame_size -= this_time_read_size;
        }
        esp_opus_enc_process(encoder, &in_frame, &out_frame);

        xRingbufferSend(xiaozhi_handle.encoder_out_ring_h, out_frame.buffer, out_frame.encoded_bytes, portMAX_DELAY);
    }
}
