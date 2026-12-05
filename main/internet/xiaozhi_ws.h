#pragma once
#include "stdbool.h"
#include "stddef.h"

void xiaozhi_ws_init(void);

void xiaozhi_ws_send_hello(void);
bool xiaozhi_ws_open_channel(void);
void xiaozhi_ws_send_detect(void);

void xiaozhi_ws_send_abort(void);

void xiaozhi_ws_send_stop_listen(void);
void xiaozhi_ws_send_start_listen(void);

void xiaozhi_ws_send_binary(char *data, size_t len);

void xiaozhi_ws_send_iot_desc(void);
void xiaozhi_ws_send_iot_state(void);