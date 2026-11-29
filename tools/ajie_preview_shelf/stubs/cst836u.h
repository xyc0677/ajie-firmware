#pragma once
#include <stdbool.h>
#include <stdint.h>
#define CST836U_MAX_POINTS 2
typedef struct cst836u_dev_t* cst836u_handle_t;
typedef struct { bool active; uint8_t id, event; uint16_t x, y; } cst836u_point_t;
typedef struct { bool touched; uint8_t count; uint16_t x, y; cst836u_point_t points[CST836U_MAX_POINTS]; uint8_t raw[15]; } cst836u_touch_t;
typedef struct { uint8_t fw, id; } cst836u_info_t;
