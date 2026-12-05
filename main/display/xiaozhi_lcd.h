#pragma once

#include "esp_lcd_panel_ops.h"


#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h" // 必须包含，提供 esp_lcd_panel_io_handle_t 定义

// 声明全局句柄
extern esp_lcd_panel_io_handle_t lcd_io_handle;
extern esp_lcd_panel_handle_t panel_handle;

void xiaozhi_lcd_init(void);