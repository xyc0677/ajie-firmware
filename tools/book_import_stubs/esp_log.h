// 主机桩：日志宏。/ Host stub: log macros.
#pragma once
#include <stdio.h>
#define ESP_LOGI(t, ...) do { (void)(t); } while (0)
#define ESP_LOGW(t, ...) do { (void)(t); } while (0)
#define ESP_LOGE(t, ...) do { (void)(t); } while (0)
