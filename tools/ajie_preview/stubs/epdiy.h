// 主机预览桩：只保留 AJie 绘制代码用到的类型。/ Host preview stub: only types the AJie drawing code uses.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct { int x, y, width, height; } EpdRect;
enum EpdDrawMode { MODE_INIT = 0, MODE_DU = 1, MODE_GC16 = 2, MODE_GL16 = 5 };
enum EpdFontFlags { EPD_DRAW_BACKGROUND = 1, EPD_DRAW_ALIGN_LEFT = 2, EPD_DRAW_ALIGN_RIGHT = 4, EPD_DRAW_ALIGN_CENTER = 8 };
enum EpdDrawError { EPD_DRAW_SUCCESS = 0 };
#ifndef AJ_STUB_EPD_ROTATION  // 另一份桩（tools/ajie_ui_fast_stubs/epdiy.h）也定义它，只留一份 / the other stub also defines it; keep one
#define AJ_STUB_EPD_ROTATION 1
enum EpdRotation { EPD_ROT_LANDSCAPE = 0, EPD_ROT_PORTRAIT = 1, EPD_ROT_INVERTED_LANDSCAPE = 2, EPD_ROT_INVERTED_PORTRAIT = 3 };
enum EpdRotation epd_get_rotation(void);
int epd_width(void);
int epd_height(void);
#endif
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb);
