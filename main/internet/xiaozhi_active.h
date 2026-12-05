#pragma once

#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_tls.h"

void xiaozhi_active_request(void);

void xiaozhi_active_uuid_v4_gen(char *uuid_str);
void xiaozhi_active_set_request_header();
void xiaozhi_active_set_request_body();
void xiaozhi_active_parse_response(char *res, int len);