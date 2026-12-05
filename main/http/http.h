#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C"
{
#endif

    extern const uint8_t image_png_start[] asm("_binary_image_png_start");
    extern const uint8_t image_png_end[] asm("_binary_image_png_end");
    void start_camera_web_server(void);

#ifdef __cplusplus
}
#endif