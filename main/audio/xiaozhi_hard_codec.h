#pragma once

#include "driver/i2c_master.h"

#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "soc/soc_caps.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

// 定义在 xiaozhi_hard_codec.c 里，这里只声明
extern i2c_master_bus_handle_t i2c0_bus_handle;

void xiaozhi_hard_codec_init(void);

void xiaozhi_hard_codec_play(uint8_t *data, uint32_t data_size);

void xiaozhi_hard_codec_record(uint8_t *data, uint32_t data_size);

void xiaozhi_hard_codec_set_volume(int volume);
void xiaozhi_hard_codec_set_mute(bool mute);