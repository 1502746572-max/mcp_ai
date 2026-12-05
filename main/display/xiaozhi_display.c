#include "display/xiaozhi_display.h"
#include "esp_lvgl_port.h"
#include "display/xiaozhi_lcd.h"
#include "cam/xiaozhi_cam.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "font_emoji.h"
#define TAG "xiaozhi_display"
#include "common/common.h"
#include <string.h>
#define LCD_H_RES 320
#define LCD_V_RES 240

#define LCD_DRAW_BUFF_HEIGHT 40

static lv_display_t *lvgl_disp = NULL;

static lv_obj_t *qr;
lv_obj_t *text_label;
lv_obj_t *emoji_label;
lv_obj_t *tip_label;

/* 摄像头预览: 图像对象 + 两块 PSRAM 缓冲(乒乓) */
static lv_obj_t *cam_img = NULL;
static lv_image_dsc_t cam_dsc[2];
static uint8_t *cam_buf[2] = {NULL, NULL};

extern const lv_font_t font_puhui_20_4;

const xiaozhi_emoji_t emoji_list[21] = {
    {.name = "neutral", .emoji = "😶"},
    {.name = "happy", .emoji = "🙂"},
    {.name = "laughing", .emoji = "😆"},
    {.name = "funny", .emoji = "😂"},
    {.name = "sad", .emoji = "😔"},
    {.name = "angry", .emoji = "😠"},
    {.name = "crying", .emoji = "😭"},
    {.name = "loving", .emoji = "😍"},
    {.name = "embarrassed", .emoji = "😳"},
    {.name = "surprised", .emoji = "😲"},
    {.name = "shocked", .emoji = "😱"},
    {.name = "thinking", .emoji = "🤔"},
    {.name = "winking", .emoji = "😉"},
    {.name = "cool", .emoji = "😎"},
    {.name = "relaxed", .emoji = "😌"},
    {.name = "delicious", .emoji = "🤤"},
    {.name = "kissy", .emoji = "😘"},
    {.name = "confident", .emoji = "😏"},
    {.name = "sleepy", .emoji = "😴"},
    {.name = "silly", .emoji = "😜"},
    {.name = "confused", .emoji = "🙄"}};

void xiaozhi_display_init(void)
{
    // 1. 横竖要颠倒过来
    // 2. rgb相关的配置都不能开
    // 3. swap_bytes 不开颜色会翻转 所以需要开启。

    xiaozhi_lcd_init();

    /* Initialize LVGL */
    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = 4,       /* LVGL task priority */
        .task_stack = 10240,      /* LVGL task stack size */
        .task_affinity = -1,      /* LVGL task pinned to core (-1 is no affinity) */
        .task_max_sleep_ms = 500, /* Maximum sleep in LVGL task */
        .timer_period_ms = 5      /* LVGL timer tick period in ms */

    };
    lvgl_port_init(&lvgl_cfg);

    uint32_t buff_size = LCD_H_RES * LCD_DRAW_BUFF_HEIGHT;

    /* Add LCD screen */
    ESP_LOGD(TAG, "Add LCD screen");
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = lcd_io_handle,   // 传入底层 SPI 句柄
        .panel_handle = panel_handle, // 传入面板句柄
        .buffer_size = buff_size,
        .double_buffer = true,
        .hres = LCD_V_RES,
        .vres = LCD_H_RES,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .flags = {
            .buff_dma = true,
            .buff_spiram = true,
            .swap_bytes = true,

        }};
    /*const lvgl_port_display_rgb_cfg_t rgb_cfg = {
        .flags = {
            .bb_mode = false,
            .avoid_tearing = false,
        }};*/
    // lvgl_disp = lvgl_port_add_disp_rgb(&disp_cfg);
    lvgl_disp = lvgl_port_add_disp(&disp_cfg);

    lvgl_port_lock(0);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0xD4D6DC), LV_PART_MAIN);
    // 1
    tip_label = lv_label_create(screen);
    lv_label_set_text(tip_label, "WELCOME");
    lv_obj_align(tip_label, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_width(tip_label, 240, LV_PART_MAIN);
    lv_obj_set_style_text_color(screen, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_text_align(tip_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(tip_label, &font_puhui_20_4, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(tip_label, LV_OPA_COVER, LV_PART_MAIN); // 不透明

    emoji_label = lv_label_create(screen);
    lv_label_set_text(emoji_label, "🙂");
    lv_obj_align(emoji_label, LV_ALIGN_CENTER, 0, -70);
    // lv_obj_set_style_width(emoji_label, 240, LV_PART_MAIN);
    // lv_obj_set_style_text_color(screen, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_text_align(emoji_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(emoji_label, font_emoji_64_init(), LV_PART_MAIN);

    text_label = lv_label_create(screen);
    lv_label_set_text(text_label, "my_ai");
    lv_obj_set_style_width(text_label, 240, LV_PART_MAIN);
    lv_obj_align_to(text_label, emoji_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

    lv_obj_set_style_text_color(screen, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_text_align(text_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_set_style_text_font(text_label, &font_puhui_20_4, LV_PART_MAIN);

    lvgl_port_unlock();
}

void xiaozhi_display_text(char *text)
{
    lvgl_port_lock(0);
    lv_label_set_text(text_label, text);
    lvgl_port_unlock();
}

void xiaozhi_display_tip(char *tip)
{
    lvgl_port_lock(0);
    lv_label_set_text(tip_label, tip);
    lvgl_port_unlock();
}
void xiaozhi_display_emoji(char *emoji)
{
    lvgl_port_lock(0);
    lv_label_set_text(tip_label, emoji);
    bool found = false;
    for (uint8_t i = 0; i < 21; i++)
    {
        if (strcmp(emoji_list[i].name, emoji) == 0)
        {
            lv_label_set_text(emoji_label, emoji_list[i].emoji);
            found = true;
        }
        if (found == false)
        {
            lv_label_set_text(emoji_label, "🙂");
        }
    }
    lvgl_port_unlock();
}

void xiaozhi_display_test(void)
{
    /*lvgl_port_lock(0);
    lv_obj_t *screen = lv_screen_active();

    lv_obj_set_style_bg_color(screen, lv_color_hex(0x003a57), LV_PART_MAIN);

    lv_obj_t *text_label = lv_label_create(screen);
    lv_label_set_text(text_label, "Hello World!");
    lv_obj_set_style_bg_color(text_label, lv_color_hex(0xFBC778), LV_PART_MAIN);
    lv_obj_set_style_text_color(screen, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(text_label, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(text_label, LV_ALIGN_CENTER, 0, 0);

    lvgl_port_unlock();*/
}

void xiaozhi_display_show_qrcode(char *data, uint32_t data_len)
{
    lvgl_port_lock(0);

    lv_color_t bg_color = lv_palette_lighten(LV_PALETTE_LIGHT_BLUE, 5);
    lv_color_t fg_color = lv_palette_darken(LV_PALETTE_BLUE, 4);

    qr = lv_qrcode_create(lv_screen_active());
    lv_qrcode_set_size(qr, 150);
    lv_qrcode_set_dark_color(qr, fg_color);
    lv_qrcode_set_light_color(qr, bg_color);

    lv_qrcode_update(qr, data, data_len);
    lv_obj_center(qr);

    // Add a border with bg_color
    lv_obj_set_style_border_color(qr, bg_color, 0);
    lv_obj_set_style_border_width(qr, 5, 0);

    lvgl_port_unlock();
}

void xiaozhi_display_delete_qrcode(void)
{
    if (qr == NULL)
    {
        return;
    }
    lvgl_port_lock(0);
    lv_obj_del(qr);
    qr = NULL;
    lvgl_port_unlock();
}

void xiaozhi_display_camera_init(void)
{
    for (int i = 0; i < 2; i++)
    {
        // JPEG 解码器要求输出缓冲 16 字节对齐(esp_jpeg_dec.h)，同时放 PSRAM
        cam_buf[i] = heap_caps_aligned_calloc(16, 1, CAM_FRAME_W * CAM_FRAME_H * 2, MALLOC_CAP_SPIRAM);
        if (cam_buf[i] == NULL)
        {
            ESP_LOGE(TAG, "cam buffer malloc failed");
            return;
        }
        cam_dsc[i].header.magic = LV_IMAGE_HEADER_MAGIC; // 必须是 0x19，否则 LVGL 认不出这是变量图像
        cam_dsc[i].header.cf = LV_COLOR_FORMAT_RGB565;
        cam_dsc[i].header.flags = 0;
        cam_dsc[i].header.w = CAM_FRAME_W;
        cam_dsc[i].header.h = CAM_FRAME_H;
        cam_dsc[i].header.stride = CAM_FRAME_W * 2;
        cam_dsc[i].data_size = CAM_FRAME_W * CAM_FRAME_H * 2;
        cam_dsc[i].data = cam_buf[i];
    }

    lvgl_port_lock(0);
    cam_img = lv_image_create(lv_screen_active());
    lv_obj_set_pos(cam_img, 0, 0);
    lv_obj_set_size(cam_img, CAM_FRAME_W, CAM_FRAME_H);
    lv_image_set_src(cam_img, &cam_dsc[0]);
    lv_obj_add_flag(cam_img, LV_OBJ_FLAG_HIDDEN);
    lvgl_port_unlock();
}

uint8_t *xiaozhi_display_camera_buffer(int idx)
{
    if (idx < 0 || idx > 1)
    {
        return NULL;
    }
    return cam_buf[idx];
}

void xiaozhi_display_camera_update(int idx)
{
    if (cam_img == NULL || idx < 0 || idx > 1)
    {
        return;
    }
    // 注意: 这里必须用有限超时，0 会无限阻塞(esp_lvgl_port.h)，会把摄像头任务卡死
    if (!lvgl_port_lock(20))
    {
        return;
    }
    lv_image_set_src(cam_img, &cam_dsc[idx]); // 乒乓换指针，天然不会命中旧缓存
    lv_obj_invalidate(cam_img);
    lvgl_port_unlock();
}

void xiaozhi_display_camera_show(bool show)
{
    if (cam_img == NULL)
    {
        return;
    }
    lvgl_port_lock(0);
    if (show)
    {
        lv_obj_remove_flag(cam_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(emoji_label, LV_OBJ_FLAG_HIDDEN); // 表情让位给画面
        lv_obj_set_pos(text_label, 0, CAM_FRAME_H + 6);   // 字幕挪到画面下方
    }
    else
    {
        lv_obj_add_flag(cam_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(emoji_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align_to(text_label, emoji_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);
    }
    lvgl_port_unlock();
}