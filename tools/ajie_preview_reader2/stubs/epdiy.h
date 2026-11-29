// 主机预览桩（阅读二期）：带旋转的 epdiy 子集。/ Host preview stub (reading phase 2): an epdiy subset with rotation.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct { int x, y, width, height; } EpdRect;
enum EpdDrawMode { MODE_INIT = 0, MODE_DU = 1, MODE_GC16 = 2, MODE_GL16 = 5 };
enum EpdFontFlags { EPD_DRAW_BACKGROUND = 1, EPD_DRAW_ALIGN_LEFT = 2, EPD_DRAW_ALIGN_RIGHT = 4, EPD_DRAW_ALIGN_CENTER = 8 };
enum EpdDrawError { EPD_DRAW_SUCCESS = 0 };
enum EpdRotation { EPD_ROT_LANDSCAPE = 0, EPD_ROT_PORTRAIT = 1, EPD_ROT_INVERTED_LANDSCAPE = 2, EPD_ROT_INVERTED_PORTRAIT = 3 };
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb);
void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb);
enum EpdRotation epd_get_rotation(void);
void epd_set_rotation(enum EpdRotation r);
int epd_rotated_display_width(void);
int epd_rotated_display_height(void);
