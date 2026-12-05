#pragma once
#include "lvgl.h"
#include <stdint.h>
#include <stdbool.h>

void xiaozhi_display_test(void);

/**
 * @brief 创建摄像头预览用的图像对象(默认隐藏)，并分配两块 PSRAM 缓冲
 */
void xiaozhi_display_camera_init(void);

/**
 * @brief 取得第 idx 块解码缓冲，供摄像头任务写入
 */
uint8_t *xiaozhi_display_camera_buffer(int idx);

/**
 * @brief 摄像头任务写完后调用，通知 LVGL 切到这块缓冲
 */
void xiaozhi_display_camera_update(int idx);

/**
 * @brief 显示/隐藏摄像头画面(显示时会自动隐藏表情、把字幕挪到底部)
 */
void xiaozhi_display_camera_show(bool show);

void xiaozhi_display_init(void);

void xiaozhi_display_show_qrcode(char *data, uint32_t data_len);

void xiaozhi_display_delete_qrcode(void);

void xiaozhi_display_text(char *text);
void xiaozhi_display_tip(char *tip);
void xiaozhi_display_emoji(char *emoji);