#include "xiaozhi_cam.h"
#include "display/xiaozhi_display.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_jpeg_common.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TAG "xiaozhi_cam"

static camera_config_t camera_config = {
    .pin_pwdn = CAM_PIN_PWDN,
    .pin_reset = CAM_PIN_RESET,
    .pin_xclk = CAM_PIN_XCLK,
    .pin_sccb_sda = -1, // i2c 在音频解码器里已经初始化过了
    .pin_sccb_scl = -1, // i2c 在音频解码器里已经初始化过了

    .pin_d7 = CAM_PIN_D7,
    .pin_d6 = CAM_PIN_D6,
    .pin_d5 = CAM_PIN_D5,
    .pin_d4 = CAM_PIN_D4,
    .pin_d3 = CAM_PIN_D3,
    .pin_d2 = CAM_PIN_D2,
    .pin_d1 = CAM_PIN_D1,
    .pin_d0 = CAM_PIN_D0,
    .pin_vsync = CAM_PIN_VSYNC,
    .pin_href = CAM_PIN_HREF,
    .pin_pclk = CAM_PIN_PCLK,

    .xclk_freq_hz = 20000000,
    .ledc_timer = LEDC_TIMER_0,
    .ledc_channel = LEDC_CHANNEL_0,

    .pixel_format = PIXFORMAT_JPEG,
    .frame_size = FRAMESIZE_240X240, // 宽度=屏幕逻辑宽度，不用旋转
    .jpeg_quality = 15,              // 预览用，太高会让帧变大、解码变慢
    .fb_count = 2,
    .fb_location = CAMERA_FB_IN_PSRAM,
    .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
    .sccb_i2c_port = 0,
};

/* 想要 320x240 全屏预览时:
 *   1. camera_config.frame_size 改回 FRAMESIZE_QVGA
 *   2. 把下面的 JPEG_ROTATE_0D 改成 JPEG_ROTATE_90D(或 270D)
 *   3. CAM_FRAME_W/H 改成 240 / 320 (硬件旋转后输出就是 240x320) */
#define CAM_JPEG_ROTATE JPEG_ROTATE_0D

/* LVGL 内部是原生 RGB565(小端字序)，字节交换由 esp_lvgl_port 在 flush 时做 */
#define CAM_JPEG_OUT_FMT JPEG_PIXEL_FORMAT_RGB565_LE

static volatile bool s_preview_on = false;
static bool s_cam_ready = false;
static TaskHandle_t s_cam_task_handle = NULL;
static jpeg_dec_handle_t s_jpeg_dec = NULL;

/**
 * @brief 打开硬件 JPEG 解码器(整个生命周期只开一次)
 */
static bool xiaozhi_cam_decoder_open(void)
{
    jpeg_dec_config_t dec_cfg = DEFAULT_JPEG_DEC_CONFIG();
    dec_cfg.output_type = CAM_JPEG_OUT_FMT;
    dec_cfg.rotate = CAM_JPEG_ROTATE;
    dec_cfg.block_enable = false;

    jpeg_error_t ret = jpeg_dec_open(&dec_cfg, &s_jpeg_dec);
    if (ret != JPEG_ERR_OK)
    {
        ESP_LOGE(TAG, "jpeg_dec_open failed: %d", ret);
        s_jpeg_dec = NULL;
        return false;
    }
    return true;
}

/**
 * @brief 把一帧 JPEG 解码到 outbuf(RGB565)
 */
bool xiaozhi_cam_decode_fb(camera_fb_t *fb, uint8_t *outbuf, int outbuf_size)
{
    if (s_jpeg_dec == NULL)
    {
        return false;
    }
    jpeg_dec_io_t io = {
        .inbuf = fb->buf,
        .inbuf_len = (int)fb->len,
        .inbuf_remain = 0,
        .outbuf = outbuf,
        .out_size = outbuf_size,
    };
    jpeg_dec_header_info_t info = {0};

    jpeg_error_t ret = jpeg_dec_parse_header(s_jpeg_dec, &io, &info);
    if (ret != JPEG_ERR_OK)
    {
        ESP_LOGW(TAG, "parse header failed: %d", ret);
        return false;
    }

    ret = jpeg_dec_process(s_jpeg_dec, &io);
    if (ret != JPEG_ERR_OK)
    {
        ESP_LOGW(TAG, "decode failed: %d", ret);
        return false;
    }
    return true;
}

/**
 * @brief 预览任务: 抓帧 -> 硬件解码成 RGB565 -> 通知 LVGL 换帧
 */
static void xiaozhi_cam_task(void *arg)
{
    uint8_t idx = 0;

    while (1)
    {
        if (!s_preview_on)
        {
            // 没开预览就别占 PSRAM 带宽
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        camera_fb_t *fb = xiaozhi_cam_get_fb();
        if (fb == NULL)
        {
            ESP_LOGW(TAG, "get fb failed");
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        uint8_t *outbuf = xiaozhi_display_camera_buffer(idx);
        if (outbuf != NULL &&
            xiaozhi_cam_decode_fb(fb, outbuf, CAM_FRAME_W * CAM_FRAME_H * 2))
        {
            xiaozhi_display_camera_update(idx);
            idx ^= 1; // 乒乓: 下一帧写另一块缓冲
        }

        xiaozhi_cam_release_fb(fb);
        vTaskDelay(pdMS_TO_TICKS(80)); // 约 12 FPS 上限
    }
}

void xiaozhi_cam_init(void)
{
    esp_err_t err = esp_camera_init(&camera_config);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "camera init failed: 0x%x", err);
        return;
    }

    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor != NULL)
    {
        ESP_LOGI(TAG, "camera ready, PID=0x%02x", sensor->id.PID);
    }

    if (!xiaozhi_cam_decoder_open())
    {
        return;
    }

    s_cam_ready = true;
}

bool xiaozhi_cam_is_ready(void)
{
    return s_cam_ready;
}

camera_fb_t *xiaozhi_cam_get_fb(void)
{
    return esp_camera_fb_get();
}

void xiaozhi_cam_release_fb(camera_fb_t *fb)
{
    esp_camera_fb_return(fb);
}

void xiaozhi_cam_deinit(void)
{
    s_preview_on = false;
    s_cam_ready = false;
    if (s_jpeg_dec != NULL)
    {
        jpeg_dec_close(s_jpeg_dec);
        s_jpeg_dec = NULL;
    }
    esp_camera_deinit();
}

void xiaozhi_cam_start_preview(void)
{
    if (!s_cam_ready)
    {
        ESP_LOGW(TAG, "camera not ready");
        return;
    }
    s_preview_on = true;

    if (s_cam_task_handle == NULL)
    {
        // 优先级 3 < LVGL 任务(4)，core0 相对空闲
        xTaskCreatePinnedToCoreWithCaps(xiaozhi_cam_task, "xiaozhi_cam_task",
                                        6 * 1024, NULL, 3, &s_cam_task_handle, 0,
                                        MALLOC_CAP_SPIRAM);
    }
}

void xiaozhi_cam_stop_preview(void)
{
    s_preview_on = false;
}

bool xiaozhi_cam_is_previewing(void)
{
    return s_preview_on;
}
