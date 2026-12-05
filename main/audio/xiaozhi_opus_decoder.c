#include "audio/xiaozhi_opus_decoder.h"
#include "esp_opus_dec.h"
#include "common/common.h"
#include "esp_heap_caps.h"
#include "audio/xiaozhi_hard_codec.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

esp_audio_dec_handle_t decoder_handle;

void xiaozhi_opus_decoder_task(void *arg);
void xiaozhi_opus_decoder_init(void)
{
    esp_opus_dec_cfg_t cfg = {
        .sample_rate = ESP_AUDIO_SAMPLE_RATE_16K,
        .channel = ESP_AUDIO_MONO,
        .frame_duration = ESP_OPUS_DEC_FRAME_DURATION_60_MS,
        .self_delimited = false,
    };

    esp_opus_dec_open(&cfg, sizeof(cfg), &decoder_handle);

    xTaskCreatePinnedToCoreWithCaps(xiaozhi_opus_decoder_task, "xiaozhi_opus_decoder_task", 16 * 1024, NULL, 8, NULL, 1, MALLOC_CAP_SPIRAM);
}

void xiaozhi_opus_decoder_task(void *arg)
{
    // 1. 这是一个输出PCM数据结构体
    // 我们给他分配8k内存 其实如果是60ms音频 16k采样率 一个帧只会输出1920字节。
    // 不过看服务器文档好像会返回24k采样率音频 所以我们干脆搞个贼大的 就是8k
    esp_audio_dec_out_frame_t output_pcm_frame = {0};
    output_pcm_frame.buffer = heap_caps_malloc(8 * 1024, MALLOC_CAP_SPIRAM);
    output_pcm_frame.len = 8 * 1024;

    // 2. 这个是解码器的输入帧(opus格式) 里面的buffer和len我们不赋值 待会儿从ringbuffer里拿
    esp_audio_dec_in_raw_t input_opus_frame = {0};

    // 3. 下面这个东西是解码函数必须要传的参数 我们也不知道是干啥的 反正就是得传 先传再说
    esp_audio_dec_info_t dec_info = {0};

    while (1)
    {
        // 4. 拿一个临时变量存一下要解码的数据长度
        size_t to_decode_data_len = 0;
        // 5.从环形缓冲区里拿到要解析的数据的长度和起始位置的指针。
        void *to_decode_data_pointer = xRingbufferReceive(xiaozhi_handle.decoder_in_ring_h, &to_decode_data_len, portMAX_DELAY);
        // 6. 把要解码的数据长度和数据指针挂到 input_frame里去
        input_opus_frame.buffer = to_decode_data_pointer;
        input_opus_frame.len = to_decode_data_len;

        // 7. 判断是否还有数据要进行解码
        while (input_opus_frame.len > 0)
        {
            // 8. 这个函数调一次只会解码一个帧，它会在input_opus_frame的buffer里取出一个帧
            // 并且更新input_opus_frame中的consumed变量，相当于告诉我们它解码的这个帧有多长
            esp_opus_dec_decode(decoder_handle, &input_opus_frame, &output_pcm_frame, &dec_info);

            // 9.解码后的数据是PCM格式的 可以直接扔给es8311播放
            xiaozhi_hard_codec_play(output_pcm_frame.buffer, output_pcm_frame.decoded_size);
            // 10. 把缓冲区指针向后移，长度往小减。这样就可以取出下一个帧了
            input_opus_frame.buffer += input_opus_frame.consumed;
            input_opus_frame.len -= input_opus_frame.consumed;
        }
        // 11. 记得释放ringbuffer 否则websocket没法继续往里面塞数据。
        vRingbufferReturnItem(xiaozhi_handle.decoder_in_ring_h, to_decode_data_pointer);
    }
}