/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 信息屏解析器主机测试：ICS 解析与重复展开、行情 JSON、JSON 路径、TRMNL 图片解码。
 * AJie info-screen parser host tests: ICS parsing and recurrence, quote JSON, JSON paths, TRMNL image decoding.
 * 用法 / Usage: tools/run_ajie_info_host_test.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_ics.h"
#include "ajie_jpath.h"
#include "ajie_market.h"
#include "ajie_trmnl_img.h"
#include "cJSON.h"

static int s_fail, s_pass;
#define CHECK(c) do { if (c) s_pass++; else { s_fail++; fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static aj_ics_event_t s_ev[400];

static int parse(const char* ics, int off_min, aj_ics_out_t* o) {
    memset(o, 0, sizeof(*o));
    o->ev = s_ev;
    o->cap = 400;
    o->dev_off_min = off_min;
    o->win_lo = aj_ics_days(2026, 11, 1) * 86400;
    o->win_hi = aj_ics_days(2027, 1, 10) * 86400;
    aj_ics_parser_t* p = aj_ics_new(o);
    // 故意按 7 字节切开喂，检验跨块拼行。/ Feed in 7-byte chunks to exercise line joining.
    const int n = (int)strlen(ics);
    for (int i = 0; i < n; i += 7) aj_ics_feed(p, ics + i, n - i < 7 ? n - i : 7);
    const int events = aj_ics_finish(p);
    aj_ics_free(p);
    aj_ics_sort(o->ev, o->n);
    return events;
}

static int64_t L(int y, int m, int d, int h, int mi) { return aj_ics_days(y, m, d) * 86400 + h * 3600 + mi * 60; }

static int count_summary(const aj_ics_out_t* o, const char* s) {
    int n = 0;
    for (int i = 0; i < o->n; i++) n += !strcmp(o->ev[i].summary, s);
    return n;
}

static const aj_ics_event_t* find_at(const aj_ics_out_t* o, const char* s, int64_t start) {
    for (int i = 0; i < o->n; i++) if (!strcmp(o->ev[i].summary, s) && o->ev[i].start == start) return &o->ev[i];
    return NULL;
}

static void test_ics(void) {
    static const char* ics =
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n"
        "BEGIN:VTIMEZONE\r\nTZID:America/New_York\r\n"
        "BEGIN:DAYLIGHT\r\nTZOFFSETFROM:-0500\r\nTZOFFSETTO:-0400\r\nTZNAME:EDT\r\nDTSTART:19700308T020000\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=2SU\r\nEND:DAYLIGHT\r\n"
        "BEGIN:STANDARD\r\nTZOFFSETFROM:-0400\r\nTZOFFSETTO:-0500\r\nTZNAME:EST\r\nDTSTART:19701101T020000\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=1SU\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
        // UTC 单次 / A single UTC event
        "BEGIN:VEVENT\r\nUID:a1\r\nDTSTART:20261128T060000Z\r\nDTEND:20261128T070000Z\r\n"
        "SUMMARY:组会\\, 第三周\r\nLOCATION:3 楼\r\nEND:VEVENT\r\n"
        // 全天，多天 / All-day spanning days
        "BEGIN:VEVENT\r\nUID:a2\r\nDTSTART;VALUE=DATE:20261130\r\nDTEND;VALUE=DATE:20261202\r\nSUMMARY:出差\r\nEND:VEVENT\r\n"
        // 纽约时区，跨夏令时结束 / New York zone across the DST end
        "BEGIN:VEVENT\r\nUID:a3\r\nDTSTART;TZID=America/New_York:20261030T090000\r\nDTEND;TZID=America/New_York:20261030T100000\r\n"
        "RRULE:FREQ=WEEKLY;COUNT=3\r\nSUMMARY:NY standup\r\nEND:VEVENT\r\n"
        // 每周一三五，带 EXDATE 与 UNTIL / Mon-Wed-Fri with EXDATE and UNTIL
        "BEGIN:VEVENT\r\nUID:a4\r\nDTSTART;TZID=Asia/Shanghai:20261102T083000\r\nDURATION:PT30M\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR;UNTIL=20261113T235959Z\r\n"
        "EXDATE;TZID=Asia/Shanghai:20261104T083000\r\nSUMMARY:晨跑\r\n"
        "BEGIN:VALARM\r\nACTION:DISPLAY\r\nDESCRIPTION:ignored\r\nEND:VALARM\r\nEND:VEVENT\r\n"
        // 每月最后一个周五 / Last Friday monthly
        "BEGIN:VEVENT\r\nUID:a5\r\nDTSTART:20260130T100000Z\r\nDTEND:20260130T110000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=-1FR\r\n"
        "SUMMARY:月结\r\nEND:VEVENT\r\n"
        // 每年生日（全天）/ Yearly birthday (all-day)
        "BEGIN:VEVENT\r\nUID:a6\r\nDTSTART;VALUE=DATE:19900105\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:生日\r\nEND:VEVENT\r\n"
        // 每天，第二次被改期 / Daily with the second instance moved
        "BEGIN:VEVENT\r\nUID:a7\r\nDTSTART:20261201T010000Z\r\nDTEND:20261201T013000Z\r\nRRULE:FREQ=DAILY;COUNT=4\r\nSUMMARY:吃药\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:a7\r\nRECURRENCE-ID:20261202T010000Z\r\nDTSTART:20261202T050000Z\r\nDTEND:20261202T053000Z\r\nSUMMARY:吃药\r\nEND:VEVENT\r\n"
        // 已取消 / Cancelled
        "BEGIN:VEVENT\r\nUID:a8\r\nDTSTART:20261129T010000Z\r\nSTATUS:CANCELLED\r\nSUMMARY:取消了\r\nEND:VEVENT\r\n"
        // 很久以前的单次，应丢掉 / Long-past single, dropped
        "BEGIN:VEVENT\r\nUID:a9\r\nDTSTART:20200101T010000Z\r\nSUMMARY:旧事\r\nEND:VEVENT\r\n"
        // 折行的长标题 / Folded long summary
        "BEGIN:VEVENT\r\nUID:a10\r\nDTSTART:20261205T020000Z\r\nSUMMARY:Folded\r\n  title here\r\nEND:VEVENT\r\n"
        // 每两周 / Every two weeks
        "BEGIN:VEVENT\r\nUID:a11\r\nDTSTART;TZID=Asia/Shanghai:20261103T190000\r\nRRULE:FREQ=WEEKLY;INTERVAL=2\r\nSUMMARY:双周会\r\nEND:VEVENT\r\n"
        // 每月 15 号与月底 / The 15th and last day monthly
        "BEGIN:VEVENT\r\nUID:a12\r\nDTSTART;VALUE=DATE:20260115\r\nRRULE:FREQ=MONTHLY;BYMONTHDAY=15,-1\r\nSUMMARY:还款\r\nEND:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    aj_ics_out_t o;
    const int events = parse(ics, 480, &o);
    CHECK(events == 13);
    CHECK(!o.overflow);
    const aj_ics_event_t* e = find_at(&o, "组会, 第三周", L(2026, 11, 28, 14, 0));
    CHECK(e && e->end == L(2026, 11, 28, 15, 0) && !e->all_day && !strcmp(e->location, "3 楼"));
    e = find_at(&o, "出差", L(2026, 11, 30, 0, 0));
    CHECK(e && e->all_day && e->end == L(2026, 12, 2, 0, 0));
    // 10/30 09:00 EDT = 13:00Z = 21:00 +8（窗口外）；11/6 09:00 EST = 14:00Z = 22:00 +8；11/13 同。
    // Oct 30 is outside the window; Nov 6 and Nov 13 09:00 EST land at 22:00 +8.
    CHECK(count_summary(&o, "NY standup") == 2);
    CHECK(find_at(&o, "NY standup", L(2026, 11, 6, 22, 0)) != NULL);
    CHECK(find_at(&o, "NY standup", L(2026, 11, 13, 22, 0)) != NULL);
    // 11/2..11/13 一三五共 6 次，去掉 11/4 剩 5 次。/ Six Mon/Wed/Fri instances minus Nov 4 = 5.
    CHECK(count_summary(&o, "晨跑") == 5);
    CHECK(find_at(&o, "晨跑", L(2026, 11, 4, 8, 30)) == NULL);
    CHECK(find_at(&o, "晨跑", L(2026, 11, 13, 8, 30)) != NULL);
    e = find_at(&o, "晨跑", L(2026, 11, 2, 8, 30));
    CHECK(e && e->end == L(2026, 11, 2, 9, 0));
    // 月结：11/27、12/25（10:00Z = 18:00）。/ Month end Fridays.
    CHECK(count_summary(&o, "月结") == 2);
    CHECK(find_at(&o, "月结", L(2026, 11, 27, 18, 0)) && find_at(&o, "月结", L(2026, 12, 25, 18, 0)));
    CHECK(count_summary(&o, "生日") == 1 && find_at(&o, "生日", L(2027, 1, 5, 0, 0)));
    // 吃药：12/1 9:00、12/2 改到 13:00、12/3、12/4。/ Daily with an override.
    CHECK(count_summary(&o, "吃药") == 4);
    CHECK(find_at(&o, "吃药", L(2026, 12, 2, 9, 0)) == NULL);
    CHECK(find_at(&o, "吃药", L(2026, 12, 2, 13, 0)) != NULL);
    CHECK(count_summary(&o, "取消了") == 0);
    CHECK(count_summary(&o, "旧事") == 0);
    CHECK(count_summary(&o, "Folded title here") == 1);
    // 双周：11/3、11/17、12/1、12/15、12/29。/ Biweekly.
    CHECK(count_summary(&o, "双周会") == 5);
    CHECK(find_at(&o, "双周会", L(2026, 12, 29, 19, 0)) != NULL);
    // 还款：11/15 11/30 12/15 12/31。/ Repayment days.
    CHECK(count_summary(&o, "还款") == 4);
    CHECK(find_at(&o, "还款", L(2026, 11, 30, 0, 0)) && find_at(&o, "还款", L(2026, 12, 31, 0, 0)));
    // 排序：同一天全天在前。/ Sorted, all-day first.
    for (int i = 1; i < o.n; i++) CHECK(aj_ics_floordiv(o.ev[i - 1].start, 86400) <= aj_ics_floordiv(o.ev[i].start, 86400));
    // 设备时区 0 时，组会在 06:00。/ With device zone 0 the meeting is at 06:00.
    parse(ics, 0, &o);
    CHECK(find_at(&o, "组会, 第三周", L(2026, 11, 28, 6, 0)) != NULL);
    CHECK(find_at(&o, "NY standup", L(2026, 11, 6, 14, 0)) != NULL);
    printf("ics: %d instances\n", o.n);
}

static char* slurp(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) exit(1);
    b[n] = 0;
    fclose(f);
    return b;
}

static void test_market(const char* dir) {
    char path[512];
    aj_quote_t q;
    snprintf(path, sizeof(path), "%s/yahoo_aapl.json", dir);
    char* s = slurp(path);
    memset(&q, 0, sizeof(q));
    CHECK(aj_market_parse_yahoo(s, &q));
    CHECK(q.price > 100 && q.npts >= 10 && q.npts <= AJ_QUOTE_PTS && q.ok);
    printf("yahoo AAPL %.2f %+.2f%% pts %d name %s\n", q.price, q.chg_pct, q.npts, q.name);
    free(s);
    snprintf(path, sizeof(path), "%s/twelvedata_aapl.json", dir);
    s = slurp(path);
    memset(&q, 0, sizeof(q));
    CHECK(aj_market_parse_twelve(s, &q));
    CHECK(q.price > 100 && q.npts >= 10);
    printf("twelve AAPL %.2f %+.2f%% pts %d\n", q.price, q.chg_pct, q.npts);
    free(s);
    snprintf(path, sizeof(path), "%s/frankfurter_usdcny.json", dir);
    s = slurp(path);
    memset(&q, 0, sizeof(q));
    CHECK(aj_market_parse_frankfurter(s, "CNY", &q));
    CHECK(q.price > 5 && q.price < 9 && q.npts >= 10);
    printf("fx USD/CNY %.4f %+.2f%% pts %d\n", q.price, q.chg_pct, q.npts);
    free(s);
    snprintf(path, sizeof(path), "%s/coingecko.json", dir);
    s = slurp(path);
    memset(&q, 0, sizeof(q));
    CHECK(aj_market_parse_coingecko(s, "ethereum", &q));
    CHECK(q.price > 100 && q.npts == AJ_QUOTE_PTS);
    printf("cg ETH %.2f %+.2f%% pts %d\n", q.price, q.chg_pct, q.npts);
    CHECK(!aj_market_parse_coingecko(s, "nosuchcoin", &q));
    free(s);
    // 分类 / Classification
    aj_quote_kind_t k;
    char id[32];
    k = aj_market_classify("USD/CNY", id, sizeof(id)); CHECK(k == AJ_Q_FX);
    k = aj_market_classify("cg:bitcoin", id, sizeof(id)); CHECK(k == AJ_Q_CRYPTO && !strcmp(id, "bitcoin"));
    k = aj_market_classify("BTC", id, sizeof(id)); CHECK(k == AJ_Q_CRYPTO && !strcmp(id, "bitcoin"));
    k = aj_market_classify("^GSPC", id, sizeof(id)); CHECK(k == AJ_Q_STOCK && !strcmp(id, "^GSPC"));
    k = aj_market_classify("600519.SS", id, sizeof(id)); CHECK(k == AJ_Q_STOCK);
    char out[24];
    aj_market_fmt_price(1234567.891, out, sizeof(out)); CHECK(!strcmp(out, "1,234,568"));
    aj_market_fmt_price(358.54, out, sizeof(out)); CHECK(!strcmp(out, "358.54"));
    aj_market_fmt_price(6.6664, out, sizeof(out)); CHECK(!strcmp(out, "6.6664"));
    aj_market_fmt_price(0.000123, out, sizeof(out)); CHECK(!strcmp(out, "0.000123"));
}

static void test_jpath(void) {
    const char* js = "{\"data\":{\"items\":[{\"n\":1},{\"n\":2.5,\"name\":\"bus 12\"}],\"ok\":true},\"count\":42,\"arr\":[1,2,3]}";
    cJSON* root = cJSON_Parse(js);
    char out[48];
    CHECK(aj_jpath_text(root, "$.count", out, sizeof(out)) && !strcmp(out, "42"));
    CHECK(aj_jpath_text(root, "count", out, sizeof(out)) && !strcmp(out, "42"));
    CHECK(aj_jpath_text(root, "data.items[1].n", out, sizeof(out)) && !strcmp(out, "2.5"));
    CHECK(aj_jpath_text(root, "$.data.items[-1].name", out, sizeof(out)) && !strcmp(out, "bus 12"));
    CHECK(aj_jpath_text(root, "data.items.0.n", out, sizeof(out)) && !strcmp(out, "1"));
    CHECK(aj_jpath_text(root, "$['data']['ok']", out, sizeof(out)) && !strcmp(out, "是"));
    CHECK(aj_jpath_text(root, "arr.length", out, sizeof(out)) && !strcmp(out, "3"));
    CHECK(aj_jpath_text(root, "arr", out, sizeof(out)) && !strcmp(out, "3"));
    CHECK(!aj_jpath_text(root, "data.nope", out, sizeof(out)));
    CHECK(!aj_jpath_text(root, "arr[9]", out, sizeof(out)));
    cJSON_Delete(root);
    root = cJSON_Parse("[{\"v\":1234567}]");
    CHECK(aj_jpath_text(root, "[0].v", out, sizeof(out)) && !strcmp(out, "1234567"));
    CHECK(aj_jpath_text(root, "$[0].v", out, sizeof(out)) && !strcmp(out, "1234567"));
    cJSON_Delete(root);
}

static uint8_t* slurp_n(const char* path, long* n) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc((size_t)*n);
    if (fread(b, 1, (size_t)*n, f) != (size_t)*n) exit(1);
    fclose(f);
    return b;
}

static void test_img(const char* dir) {
    // 4x2 1 位 BMP（自底向上），第一行黑白黑白。/ A 4x2 1-bit bottom-up BMP.
    uint8_t bmp[62 + 8];
    memset(bmp, 0, sizeof(bmp));
    bmp[0] = 'B'; bmp[1] = 'M';
    bmp[2] = sizeof(bmp);
    bmp[10] = 62;
    bmp[14] = 40; bmp[18] = 4; bmp[22] = 2; bmp[26] = 1; bmp[28] = 1;
    // 调色板：0 黑 1 白 / Palette: 0 black, 1 white
    bmp[54 + 4] = 0xFF; bmp[54 + 5] = 0xFF; bmp[54 + 6] = 0xFF;
    bmp[62] = 0xF0;      // 底行全白左半 / Bottom row: 1111 -> white
    bmp[66] = 0x50;      // 顶行 0101 -> 黑白黑白 / Top row: 0101
    uint8_t* px = NULL;
    int w = 0, h = 0;
    CHECK(aj_img_decode(bmp, sizeof(bmp), &px, &w, &h) == 0);
    CHECK(w == 4 && h == 2);
    if (px) {
        CHECK(px[0] == 0 && px[1] == 255 && px[2] == 0 && px[3] == 255);
        CHECK(px[4] == 255 && px[7] == 255);
        free(px);
    }
    // 1 位灰度 PNG，8x2：第一行 0xAA，第二行 0x0F。/ A 1-bit gray PNG 8x2.
    char path[512];
    long n;
    snprintf(path, sizeof(path), "%s/gray1_8x2.png", dir);
    uint8_t* png = slurp_n(path, &n);
    px = NULL;
    int rc = aj_img_decode(png, (size_t)n, &px, &w, &h);
    CHECK(rc == 0);
    CHECK(w == 8 && h == 2);
    if (px) {
        CHECK(px[0] == 255 && px[1] == 0 && px[2] == 255 && px[7] == 0);
        CHECK(px[8] == 0 && px[11] == 0 && px[12] == 255 && px[15] == 255);
        free(px);
    }
    free(png);
    snprintf(path, sizeof(path), "%s/pal2_4x1.png", dir);
    png = slurp_n(path, &n);
    px = NULL;
    CHECK(aj_img_decode(png, (size_t)n, &px, &w, &h) == 0 && w == 4 && h == 1);
    if (px) { CHECK(px[0] == 0 && px[1] == 85 && px[2] == 170 && px[3] == 255); free(px); }
    free(png);
    snprintf(path, sizeof(path), "%s/rgb_2x2.png", dir);
    png = slurp_n(path, &n);
    px = NULL;
    CHECK(aj_img_decode(png, (size_t)n, &px, &w, &h) == 0 && w == 2 && h == 2);
    if (px) { CHECK(px[1] == 0 && px[2] == 255 && px[0] > 50 && px[0] < 100); free(px); }
    free(png);
    // 适配：800x480 横图旋转后放进 684x1216。/ Fit: an 800x480 landscape image rotated into 684x1216.
    aj_img_fit_t f;
    aj_img_plan(800, 480, 684, 1216, AJ_IMG_ROTATE_AUTO, &f);
    CHECK(f.rotate && f.dw == 684 && f.dh == 1140 && f.dx == 0 && f.dy == 38);
    aj_img_plan(684, 1216, 684, 1216, AJ_IMG_ROTATE_AUTO, &f);
    CHECK(!f.rotate && f.dw == 684 && f.dh == 1216);
}

int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : "tools/ajie_info_fixtures";
    test_ics();
    test_market(dir);
    test_jpath();
    test_img(dir);
    // 额外：解析一个真实 ICS 文件并打印。/ Extra: parse a real ICS file and print it.
    if (argc > 2) {
        char* ics = slurp(argv[2]);
        aj_ics_out_t o;
        const int events = parse(ics, 480, &o);
        printf("%s: %d VEVENTs, %d instances in window%s\n", argv[2], events, o.n, o.overflow ? " (overflow)" : "");
        for (int i = 0; i < o.n && i < 12; i++) {
            int y, m, d;
            aj_ics_civil(aj_ics_floordiv(o.ev[i].start, 86400), &y, &m, &d);
            printf("  %04d-%02d-%02d %s %s\n", y, m, d, o.ev[i].all_day ? "全天" : "", o.ev[i].summary);
        }
        free(ics);
    }
    printf("%d passed, %d failed\n", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
