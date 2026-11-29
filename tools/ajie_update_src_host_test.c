/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 在线更新“来源选择”主机测试：备用清单地址、mirrors 解析、按来源重试；最后用本地 HTTP 模拟服务
 * （tools/ajie_update_mock_server.py）走一遍“主地址 500 / 超时 → 镜像成功”。用法：ajie_update_src_host_test <端口>
 *
 * Host test for update source selection: fallback manifest URLs, parsing mirrors, retrying source by source; then a run
 * against the local mock HTTP server (500 / timeout on the primary -> the mirror succeeds). Usage: test <port>
 */
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "ajie_update_src.h"

#define DEF "https://main.example/update.json"
#define FB1 "https://m1.example/update.json"
#define FB2 "https://m2.example/update.json"

static void test_candidates(void) {
    const char* c[3];
    assert(ajie_upd_manifest_candidates(DEF, DEF, FB1, FB2, c) == 3);
    assert(!strcmp(c[0], DEF) && !strcmp(c[1], FB1) && !strcmp(c[2], FB2));
    // 用户自己的地址：没有备用。/ A user-entered URL: no fallbacks.
    assert(ajie_upd_manifest_candidates("https://mine.example/u.json", DEF, FB1, FB2, c) == 1);
    assert(!strcmp(c[0], "https://mine.example/u.json"));
    // 空地址 = 不检查。/ Empty = no checks.
    assert(ajie_upd_manifest_candidates("", DEF, FB1, FB2, c) == 0);
    assert(ajie_upd_manifest_candidates(NULL, DEF, FB1, FB2, c) == 0);
}

static void test_parse_mirrors(void) {
    char urls[AJ_UPD_MAX_MIRRORS][AJ_UPD_URL_MAX];
    cJSON* j = cJSON_Parse("{\"url\":\"https://main.example/a.bin\",\"mirrors\":[\"https://m1.example/a.bin\","
                           "\"ftp://bad.example/a.bin\",5,\"https://main.example/a.bin\",\"https://m1.example/a.bin\","
                           "\"http://m2.example/a.bin\",\"https://m3.example/a.bin\",\"https://m4.example/a.bin\"]}");
    assert(j);
    int n = ajie_upd_parse_mirrors(j, "https://main.example/a.bin", urls, AJ_UPD_MAX_MIRRORS);
    assert(n == 3);  // 非 http(s)、非字符串、与主地址相同、重复的都丢掉，最多 3 个 / bad, non-string, primary and duplicates dropped; at most 3
    assert(!strcmp(urls[0], "https://m1.example/a.bin"));
    assert(!strcmp(urls[1], "http://m2.example/a.bin"));
    assert(!strcmp(urls[2], "https://m3.example/a.bin"));
    cJSON_Delete(j);
    // 没有 mirrors 字段 / 不是数组 / No field or not an array.
    j = cJSON_Parse("{\"url\":\"x\"}");
    assert(ajie_upd_parse_mirrors(j, "x", urls, 3) == 0);
    cJSON_Delete(j);
    j = cJSON_Parse("{\"mirrors\":\"https://m1.example/a.bin\"}");
    assert(ajie_upd_parse_mirrors(j, "x", urls, 3) == 0);
    cJSON_Delete(j);
    assert(ajie_upd_parse_mirrors(NULL, "x", urls, 3) == 0);
    // 超长地址被拒。/ Over-long URLs are refused.
    char big[AJ_UPD_URL_MAX + 40];
    memset(big, 'a', sizeof(big));
    memcpy(big, "https://", 8);
    big[sizeof(big) - 1] = 0;
    j = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(j, "mirrors");
    cJSON_AddItemToArray(arr, cJSON_CreateString(big));
    assert(ajie_upd_parse_mirrors(j, "x", urls, 3) == 0);
    cJSON_Delete(j);
}

typedef struct { int calls; int ok_at; int abort_at; char seen[4][64]; } script_t;

static aj_src_result_t script_fn(const char* url, int index, void* user) {
    script_t* s = user;
    assert(index == s->calls || s->calls == index);  // 索引随调用递增（无空来源时）/ index grows with the calls (no empty sources)
    if (s->calls < 4) snprintf(s->seen[s->calls], 64, "%s", url);
    int me = s->calls++;
    if (me == s->abort_at) return AJ_SRC_ABORT;
    return me == s->ok_at ? AJ_SRC_OK : AJ_SRC_RETRY;
}

static void test_try_sources(void) {
    char m[AJ_UPD_MAX_MIRRORS][AJ_UPD_URL_MAX] = { "https://m1/a", "https://m2/a", "https://m3/a" };
    int tried = 0;
    script_t s = { .ok_at = 0, .abort_at = -1 };
    assert(ajie_upd_try_sources("https://p/a", m, 3, script_fn, &s, &tried) == AJ_SRC_OK && tried == 1 && s.calls == 1);
    s = (script_t){ .ok_at = 2, .abort_at = -1 };  // 主地址和第一个镜像失败，第二个镜像成功 / primary and first mirror fail, second mirror works
    assert(ajie_upd_try_sources("https://p/a", m, 3, script_fn, &s, &tried) == AJ_SRC_OK && tried == 3);
    assert(!strcmp(s.seen[0], "https://p/a") && !strcmp(s.seen[1], "https://m1/a") && !strcmp(s.seen[2], "https://m2/a"));
    s = (script_t){ .ok_at = -1, .abort_at = -1 };  // 全部失败：每个来源只试一次 / all fail: each source once
    assert(ajie_upd_try_sources("https://p/a", m, 3, script_fn, &s, &tried) == AJ_SRC_RETRY && tried == 4 && s.calls == 4);
    s = (script_t){ .ok_at = -1, .abort_at = 1 };  // 中途取消：不再继续 / cancelled midway: stop
    assert(ajie_upd_try_sources("https://p/a", m, 3, script_fn, &s, &tried) == AJ_SRC_ABORT && tried == 2);
    s = (script_t){ .ok_at = 0, .abort_at = -1 };  // 没有镜像 / no mirrors
    assert(ajie_upd_try_sources("https://p/a", m, 0, script_fn, &s, &tried) == AJ_SRC_OK && tried == 1);
}

/* ---- 真 HTTP：本地模拟服务 / Real HTTP against the local mock ---- */

static int g_port;
typedef struct { char body[256]; int status; int timeout_ms; } http_t;

// 极简 HTTP/1.0 GET，带接收超时。/ Tiny HTTP/1.0 GET with a receive timeout.
static aj_src_result_t http_fn(const char* path, int index, void* user) {
    http_t* h = user;
    (void)index;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct timeval tv = { .tv_sec = h->timeout_ms / 1000, .tv_usec = (h->timeout_ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)g_port) };
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr*)&a, sizeof(a)) != 0) { close(fd); return AJ_SRC_RETRY; }
    char req[200];
    snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: 127.0.0.1\r\n\r\n", path);
    if (write(fd, req, strlen(req)) < 0) { close(fd); return AJ_SRC_RETRY; }
    char buf[1024];
    size_t n = 0;
    ssize_t r;
    while ((r = read(fd, buf + n, sizeof(buf) - 1 - n)) > 0) n += (size_t)r;
    close(fd);
    if (r < 0 || n == 0) return AJ_SRC_RETRY;  // 超时或没数据 / timeout or no data
    buf[n] = 0;
    h->status = atoi(buf + 9);
    if (h->status != 200) return AJ_SRC_RETRY;
    char* body = strstr(buf, "\r\n\r\n");
    if (!body) return AJ_SRC_RETRY;
    cJSON* j = cJSON_Parse(body + 4);  // 不是 JSON 也换下一个 / not JSON: next source
    if (!j) return AJ_SRC_RETRY;
    cJSON_Delete(j);
    snprintf(h->body, sizeof(h->body), "%s", body + 4);
    return AJ_SRC_OK;
}

static void test_http(void) {
    char m[AJ_UPD_MAX_MIRRORS][AJ_UPD_URL_MAX] = { "/ok", "/ok" };
    int tried = 0;
    http_t h = { .timeout_ms = 800 };
    // 主地址 500 → 镜像成功。/ Primary 500 -> the mirror works.
    assert(ajie_upd_try_sources("/err500", m, 1, http_fn, &h, &tried) == AJ_SRC_OK && tried == 2);
    assert(strstr(h.body, "9.9.9"));
    // 主地址超时 → 镜像成功。/ Primary times out -> the mirror works.
    memset(&h, 0, sizeof(h)); h.timeout_ms = 800;
    assert(ajie_upd_try_sources("/hang", m, 1, http_fn, &h, &tried) == AJ_SRC_OK && tried == 2);
    // 主地址返回被拦截的网页（200 但不是 JSON）→ 镜像。/ Primary returns an interception page -> the mirror.
    memset(&h, 0, sizeof(h)); h.timeout_ms = 800;
    assert(ajie_upd_try_sources("/html", m, 1, http_fn, &h, &tried) == AJ_SRC_OK && tried == 2);
    // 全部失败：试完所有来源后报失败。/ All fail: every source is tried, then failure.
    char bad[AJ_UPD_MAX_MIRRORS][AJ_UPD_URL_MAX] = { "/err500", "/hang" };
    memset(&h, 0, sizeof(h)); h.timeout_ms = 500;
    assert(ajie_upd_try_sources("/err500", bad, 2, http_fn, &h, &tried) == AJ_SRC_RETRY && tried == 3);
}

int main(int argc, char** argv) {
    test_candidates();
    test_parse_mirrors();
    test_try_sources();
    if (argc > 1) {
        g_port = atoi(argv[1]);
        test_http();
        puts("http fallback OK");
    }
    puts("ajie_update_src host test OK");
    return 0;
}
