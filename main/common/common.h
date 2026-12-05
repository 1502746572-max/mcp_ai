#pragma once
#include <stdbool.h>
#include "esp_afe_sr_models.h"
#include "esp_afe_sr_iface.h"
#include "freertos/ringbuf.h"
#include "freertos/event_groups.h"

typedef enum
{
    XIAOZHI_STATUS_IDLE,      // 小智啥也没干 既没说话也没监听
    XIAOZHI_STATUS_LISTENING, // 小智正在听我们说
    XIAOZHI_STATUS_SPEAKING,  // 小智正在说话
} xiaozhi_status_enum;

typedef struct
{
    char *websocket_url;
    char *websocket_token;
    bool active_flag;  // 激活标志
    char *active_code; // 用来保存激活码
    char *mac_str;
    char *uuid; // 这个也叫client_id

    RingbufHandle_t sr2encoder_ringbuffer_handle;
    RingbufHandle_t encoder_out_ring_h;
    RingbufHandle_t decoder_in_ring_h;

    bool wake_flag;
    vad_state_t last_vad_state;
    vad_state_t current_vad_state;

    void (*wake_callback)(void);
    void (*vad_changed_callback)(void);

    void (*ws_textframe_process)(char *data, int data_len);

    void (*ws_binaryframe_process)(char *data, int data_len);

    /*void (*wake_callback)(void);
    void (*vad_changed_callback)(void);*/

    EventGroupHandle_t event_group_h;

    xiaozhi_status_enum current_state;

} xiaozhi_handle_t;

#define XIAOZHI_EVENT_WS_CONNECTED BIT0
#define XIAOZHI_EVENT_RECEIVE_HELLO BIT1
typedef struct
{
    char *name; // 显示的文本
    char *emoji;
} xiaozhi_emoji_t;

extern xiaozhi_handle_t xiaozhi_handle;