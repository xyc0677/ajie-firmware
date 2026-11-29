/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 开机画面：居中的 AJie 字标、随机一首读书诗、底部细进度条。见 ajie_splash.h。
 * AJie boot splash: a centered AJie wordmark, a random reading poem and a thin progress bar.
 */
#include "ajie_splash.h"
#include "ajie_prefs.h"

#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "ui_kit.h"

#define BAR_W 280
#define BAR_H 8
#define BAR_Y (AJ_H - 150)

EpdRect ajie_splash_progress(uint8_t* fb, int step) {
    EpdRect area = { (AJ_W - BAR_W) / 2 - 4, BAR_Y - 4, BAR_W + 8, BAR_H + 8 };
    ui_clear_rect_fast(fb, area);
    aj_progress(fb, (EpdRect){ (AJ_W - BAR_W) / 2, BAR_Y, BAR_W, BAR_H }, step * 100 / AJIE_SPLASH_STEPS, AJ_LINE);
    return area;
}

static bool is_english(const char* s) {
    for (; *s; s++) {
        if ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) return true;
    }
    return false;
}

void ajie_splash_draw(uint8_t* fb, int step) {
    ui_clear_page(fb);
    const int top = 300;
    const char* brand = ajie_prefs_device_name();
    const int bpx = aj_fit_px(brand, 160, 56, AJ_W - 80, true);  // 名称长就缩小，垂直居中到原位置 / long names shrink, kept centred on the old spot
    aj_text_center_t(fb, AJ_W / 2, top + (160 - bpx) / 2, bpx, brand, true, AJ_T_INK, 15);
    aj_text_center_t(fb, AJ_W / 2, top + 196, AJ_PX_SMALL, "小纸 Pico", false, AJ_T_HINT, 15);

    char poem[512];
    const int idx = aj_poem_boot_index();
    int y = top + 330;
    if (idx >= 0 && aj_poem_line(idx, poem, sizeof(poem))) {
        char* field[12];
        int nf = 0;
        char* save = NULL;
        for (char* t = strtok_r(poem, "|", &save); t && nf < 12; t = strtok_r(NULL, "|", &save)) field[nf++] = t;
        if (nf >= 3) {
            const bool en = is_english(field[2]);
            const int px = en ? 28 : 34;
            const int lh = en ? 46 : 60;
            for (int i = 2; i < nf && y + lh < BAR_Y - 120; i++) {
                if (aj_text_w(px, field[i], false) <= AJ_W - 2 * AJ_MARGIN) {
                    aj_text_center_t(fb, AJ_W / 2, y, px, field[i], false, AJ_T_SUB, 15);
                    y += lh;
                } else {
                    y = aj_text_wrap_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, px, lh, field[i], 3, false, AJ_T_SUB, 15);
                }
            }
            char by[128];
            if (en) snprintf(by, sizeof(by), "— %s", field[1]);
            else snprintf(by, sizeof(by), "—— %s", field[1]);
            aj_text_center_t(fb, AJ_W / 2, y + 16, AJ_PX_TINY, by, false, AJ_T_HINT, 15);
        }
    }
    ajie_splash_progress(fb, step);
}
