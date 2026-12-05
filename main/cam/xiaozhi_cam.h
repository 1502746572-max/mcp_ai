#ifndef XIAOZHI_CAM_H
#define XIAOZHI_CAM_H

#include "esp_camera.h"
#include <stdbool.h>

/* 以下引脚与原理图(第4页 OV2640)逐一对应，已核对，不要随意改动 */
#define CAM_PIN_PWDN -1
#define CAM_PIN_RESET -1 // 硬件上拉，没接 GPIO
#define CAM_PIN_XCLK 37 // CAM_MCLK  = P37

#define CAM_PIN_SIOD 0 // CAM_SIOD = I2C_SDA = P0(与 ES8311 共用 I2C0)
#define CAM_PIN_SIOC 1 // CAM_SIOC = I2C_SCL = P1

/* 注意: 这里的 D0~D7 对应摄像头实际的 CAM_D2~CAM_D9 */
#define CAM_PIN_D7 38 // CAM_D9 = P38
#define CAM_PIN_D6 36 // CAM_D8 = P36
#define CAM_PIN_D5 35 // CAM_D7 = P35
#define CAM_PIN_D4 33 // CAM_D6 = P33
#define CAM_PIN_D3 10 // CAM_D5 = P10
#define CAM_PIN_D2 12 // CAM_D4 = P12
#define CAM_PIN_D1 11 // CAM_D3 = P11
#define CAM_PIN_D0 9  // CAM_D2 = P9

#define CAM_PIN_VSYNC 41 // P41
#define CAM_PIN_HREF 39  // P39
#define CAM_PIN_PCLK 34  // P34

/* 预览分辨率: 宽度等于屏幕逻辑宽度(240)，不需要旋转 */
#define CAM_FRAME_W 240
#define CAM_FRAME_H 240

/**
 * @brief 初始化摄像头
 * @note 必须在 xiaozhi_sr_init() 之后调用，因为要复用那里初始化好的 I2C0
 */
void xiaozhi_cam_init(void);

/**
 * @brief 摄像头是否初始化成功
 */
bool xiaozhi_cam_is_ready(void);

/**
 * @brief 取一帧
 */
camera_fb_t *xiaozhi_cam_get_fb(void);

/**
 * @brief 释放帧缓冲
 */
void xiaozhi_cam_release_fb(camera_fb_t *fb);

/**
 * @brief 把一帧 JPEG 硬件解码成 RGB565 放进 outbuf
 * @param outbuf 必须是 16 字节对齐的缓冲(建议用 heap_caps_aligned_calloc(16,...))
 * @return true 解码成功
 * @note  输出是 LVGL 原生 RGB565 字序(小端)，直接推屏前需要按字节交换
 */
bool xiaozhi_cam_decode_fb(camera_fb_t *fb, uint8_t *outbuf, int outbuf_size);

/**
 * @brief 反初始化
 */
void xiaozhi_cam_deinit(void);

/**
 * @brief 开始往屏幕上刷预览
 */
void xiaozhi_cam_start_preview(void);

/**
 * @brief 停止预览(任务保留，只是不再抓帧)
 */
void xiaozhi_cam_stop_preview(void);

/**
 * @brief 预览是否开启
 */
bool xiaozhi_cam_is_previewing(void);

#endif // XIAOZHI_CAM_H
