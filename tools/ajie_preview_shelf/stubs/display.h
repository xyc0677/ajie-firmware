#pragma once
#include "epdiy.h"
#include "epd_highlevel.h"
typedef struct { int dummy; } EpdWaveform;
enum EpdDrawError update_display_area_with(EpdiyHighlevelState* hl, const EpdWaveform* w, enum EpdDrawMode m, EpdRect a);
void guard_draw_result(EpdiyHighlevelState* hl, enum EpdDrawError r);
static inline void display_note_image_page(int area_milli) { (void)area_milli; }
