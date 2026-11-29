/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie Calibre 无线连接（设备端）。说明见 ajie_calibre.h。
 * AJie Calibre wireless (device side). See ajie_calibre.h.
 */
#include "ajie_calibre.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_sysx.h"
#include "book_progress.h"
#include "book_store.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "psa/crypto.h"

static const char* TAG = "ajie_calibre";

// Calibre 操作码。/ Calibre opcodes.
enum {
    OP_OK = 0, OP_SET_CALIBRE_DEVICE_INFO = 1, OP_SET_CALIBRE_DEVICE_NAME = 2, OP_GET_DEVICE_INFORMATION = 3,
    OP_TOTAL_SPACE = 4, OP_FREE_SPACE = 5, OP_GET_BOOK_COUNT = 6, OP_SEND_BOOKLISTS = 7, OP_SEND_BOOK = 8,
    OP_GET_INITIALIZATION_INFO = 9, OP_BOOK_DONE = 11, OP_NOOP = 12, OP_DELETE_BOOK = 13,
    OP_GET_BOOK_FILE_SEGMENT = 14, OP_GET_BOOK_METADATA = 15, OP_SEND_BOOK_METADATA = 16, OP_DISPLAY_MESSAGE = 17,
    OP_CALIBRE_BUSY = 18, OP_SET_LIBRARY_INFO = 19, OP_ERROR = 20,
};

static const uint16_t k_bcast_ports[] = { 54982, 48123, 39001, 44044, 59678 };
#define MSG_MAX (4 * 1024 * 1024)
#define CHUNK 16384

static aj_cal_status_t s_st;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_task;
static volatile bool s_quit;
static volatile int s_new, s_deletes;
static int s_sock = -1;

#define ST_SET(stmt) do { portENTER_CRITICAL(&s_lock); stmt; portEXIT_CRITICAL(&s_lock); } while (0)

void ajie_calibre_status(aj_cal_status_t* out) { portENTER_CRITICAL(&s_lock); *out = s_st; portEXIT_CRITICAL(&s_lock); }
bool ajie_calibre_running(void) { return s_task != NULL; }
int ajie_calibre_take_new(void) { const int n = s_new; s_new -= n; return n; }
int ajie_calibre_take_deletes(void) { const int n = s_deletes; s_deletes -= n; return n; }

static void set_state(aj_cal_state_t st, const char* msg) {
    portENTER_CRITICAL(&s_lock);
    s_st.state = st;
    snprintf(s_st.msg, sizeof(s_st.msg), "%s", msg ? msg : "");
    portEXIT_CRITICAL(&s_lock);
}

/* ---- 套接字 / Sockets ---- */

// 读满 n 字节；超时只用来检查退出。/ Read exactly n bytes; timeouts only poll for quit.
static bool recv_all(int s, void* buf, size_t n) {
    uint8_t* p = buf;
    while (n > 0) {
        if (s_quit) return false;
        const int got = recv(s, p, n, 0);
        if (got > 0) { p += got; n -= (size_t)got; continue; }
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return false;
    }
    return true;
}

static bool send_all(int s, const void* buf, size_t n) {
    const uint8_t* p = buf;
    while (n > 0) {
        const int put = send(s, p, n, 0);
        if (put > 0) { p += put; n -= (size_t)put; continue; }
        if (put < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !s_quit) continue;
        return false;
    }
    return true;
}

// 发一条：十进制长度紧跟 [op, payload]。payload 会被释放。/ Send "length[op, payload]"; frees payload.
static bool send_msg(int s, int op, cJSON* payload) {
    cJSON* arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, cJSON_CreateNumber(op));
    cJSON_AddItemToArray(arr, payload ? payload : cJSON_CreateObject());
    char* text = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (!text) return false;
    char head[16];
    const size_t len = strlen(text);
    const int hn = snprintf(head, sizeof(head), "%u", (unsigned)len);
    const bool ok = send_all(s, head, (size_t)hn) && send_all(s, text, len);
    free(text);
    return ok;
}

// 收一条，返回解析好的 JSON 数组（调用方释放）。/ Receive one message as a parsed JSON array (caller frees).
static cJSON* recv_msg(int s) {
    char digits[12];
    int nd = 0;
    for (;;) {
        char c;
        if (!recv_all(s, &c, 1)) return NULL;
        if (c == '[') break;
        if (c < '0' || c > '9' || nd >= 10) return NULL;
        digits[nd++] = c;
    }
    digits[nd] = 0;
    const long len = nd ? strtol(digits, NULL, 10) : 0;
    if (len < 2 || len > MSG_MAX) return NULL;
    char* buf = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return NULL;
    buf[0] = '[';
    if (!recv_all(s, buf + 1, (size_t)len - 1)) { free(buf); return NULL; }
    buf[len] = 0;
    cJSON* j = cJSON_Parse(buf);
    free(buf);
    if (!cJSON_IsArray(j) || !cJSON_IsNumber(cJSON_GetArrayItem(j, 0))) { cJSON_Delete(j); return NULL; }
    return j;
}

static int tcp_connect(uint32_t ip_be, uint16_t port) {
    const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = ip_be };
    const int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
    int r = connect(s, (struct sockaddr*)&a, sizeof(a));
    if (r < 0 && errno == EINPROGRESS) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        struct timeval tv = { .tv_sec = 5 };
        r = select(s + 1, NULL, &w, NULL, &tv) == 1 ? 0 : -1;
        if (r == 0) {
            int e = 0;
            socklen_t el = sizeof(e);
            getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &el);
            if (e) r = -1;
        }
    }
    if (r < 0) { close(s); return -1; }
    fcntl(s, F_SETFL, fl);
    struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct timeval stv = { .tv_sec = 30 };
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return s;
}

// 广播找 Calibre；回复形如 "calibre wireless device client (on HOST);CS_PORT,PORT"。
// Broadcast discovery; the reply looks like "calibre wireless device client (on HOST);CS_PORT,PORT".
static bool discover(uint32_t* ip_be, uint16_t* port, char* name, size_t nn) {
    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) return false;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    struct timeval tv = { .tv_sec = 0, .tv_usec = 300000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    bool found = false;
    for (unsigned i = 0; i < sizeof(k_bcast_ports) / sizeof(k_bcast_ports[0]) && !found && !s_quit; i++) {
        struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(k_bcast_ports[i]), .sin_addr.s_addr = htonl(INADDR_BROADCAST) };
        sendto(s, "hello", 5, 0, (struct sockaddr*)&to, sizeof(to));
        for (int k = 0; k < 3 && !found; k++) {
            char buf[160];
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            const int n = recvfrom(s, buf, sizeof(buf) - 1, 0, (struct sockaddr*)&from, &fl);
            if (n <= 0) continue;
            buf[n] = 0;
            const char* semi = strchr(buf, ';');
            const char* comma = semi ? strchr(semi, ',') : NULL;
            if (!comma) continue;
            const long p = strtol(comma + 1, NULL, 10);
            if (p <= 0 || p > 65535) continue;
            *ip_be = from.sin_addr.s_addr;
            *port = (uint16_t)p;
            const char* on = strstr(buf, "(on ");
            const char* close_p = on ? strchr(on, ')') : NULL;
            if (on && close_p && close_p > on + 4) snprintf(name, nn, "%.*s", (int)(close_p - on - 4), on + 4);
            else snprintf(name, nn, "%s", inet_ntoa(from.sin_addr));
            found = true;
        }
    }
    close(s);
    return found;
}

// 手动地址 "host[:port]"（只认 IPv4 点分或可解析主机名）。/ Manual "host[:port]".
static bool manual_addr(uint32_t* ip_be, uint16_t* port, char* name, size_t nn) {
    char h[72];
    ajie_sysx_calibre_host(h, sizeof(h));
    if (!h[0]) return false;
    *port = 9090;
    char* colon = strchr(h, ':');
    if (colon) { *colon = 0; const long p = strtol(colon + 1, NULL, 10); if (p > 0 && p < 65536) *port = (uint16_t)p; }
    struct in_addr a;
    if (inet_aton(h, &a)) *ip_be = a.s_addr;
    else {
        struct hostent* he = gethostbyname(h);
        if (!he || !he->h_addr_list[0]) return false;
        memcpy(ip_be, he->h_addr_list[0], 4);
    }
    snprintf(name, nn, "%.47s", h);
    return true;
}

/* ---- 协议 / Protocol ---- */

static void sha1_hex(const char* a, const char* b, char out[41]) {
    out[0] = 0;
    const size_t la = strlen(a), lb = strlen(b);
    uint8_t* buf = malloc(la + lb + 1);
    if (!buf) return;
    memcpy(buf, a, la);
    memcpy(buf + la, b, lb);
    uint8_t h[20];
    size_t hl = 0;
    psa_crypto_init();
    if (psa_hash_compute(PSA_ALG_SHA_1, buf, la + lb, h, sizeof(h), &hl) == PSA_SUCCESS && hl == 20)
        for (int i = 0; i < 20; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
    free(buf);
}

static const char* device_uuid(void) {
    static char uuid[40];
    if (!uuid[0]) {
        uint8_t m[6] = {0};
        esp_read_mac(m, ESP_MAC_WIFI_STA);
        snprintf(uuid, sizeof(uuid), "ajie-pico-%02x%02x%02x%02x%02x%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    return uuid;
}

static cJSON* init_reply(const cJSON* p) {
    cJSON* r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "versionOK", true);
    cJSON_AddNumberToObject(r, "maxBookContentPacketLen", CHUNK);
    cJSON* ext = cJSON_AddArrayToObject(r, "acceptedExtensions");
    static const char* const exts[] = { "epub", "txt", "pdf", "cbz" };
    for (int i = 0; i < 4; i++) cJSON_AddItemToArray(ext, cJSON_CreateString(exts[i]));
    cJSON* epl = cJSON_AddObjectToObject(r, "extensionPathLengths");
    for (int i = 0; i < 4; i++) cJSON_AddNumberToObject(epl, exts[i], 120);
    const cJSON* ch = cJSON_GetObjectItem(p, "passwordChallenge");
    char pass[72];
    ajie_sysx_calibre_pass(pass, sizeof(pass));
    if (cJSON_IsString(ch) && ch->valuestring[0]) {
        char hex[41];
        sha1_hex(pass, ch->valuestring, hex);
        cJSON_AddStringToObject(r, "passwordHash", hex);
    } else cJSON_AddStringToObject(r, "passwordHash", "");
    cJSON_AddBoolToObject(r, "canStreamBooks", true);
    cJSON_AddBoolToObject(r, "canStreamMetadata", true);
    cJSON_AddBoolToObject(r, "canReceiveBookBinary", true);
    cJSON_AddBoolToObject(r, "canDeleteMultipleBooks", true);
    cJSON_AddBoolToObject(r, "canUseCachedMetadata", false);
    cJSON_AddBoolToObject(r, "cacheUsesLpaths", true);
    cJSON_AddBoolToObject(r, "canSendOkToSendbook", true);
    cJSON_AddBoolToObject(r, "canAcceptLibraryInfo", true);
    cJSON_AddBoolToObject(r, "willAskForUpdateBooks", false);
    cJSON_AddBoolToObject(r, "useUuidFileNames", false);
    cJSON_AddNumberToObject(r, "ccVersionNumber", 128);
    cJSON_AddNumberToObject(r, "coverHeight", 0);
    cJSON_AddStringToObject(r, "deviceKind", "AJie Pico");
    cJSON_AddStringToObject(r, "deviceName", "AJie");
    cJSON_AddStringToObject(r, "appName", "AJie");
    const cJSON* lib = cJSON_GetObjectItem(p, "currentLibraryName");
    if (cJSON_IsString(lib)) ST_SET(snprintf(s_st.library, sizeof(s_st.library), "%s", lib->valuestring));
    return r;
}

// Calibre 的 lpath 取文件名，去掉 FAT 不认的字符。/ Take the file name of Calibre's lpath, dropping FAT-invalid chars.
static void safe_name(const char* lpath, char* out, size_t n) {
    const char* b = strrchr(lpath, '/');
    b = b ? b + 1 : lpath;
    size_t k = 0;
    for (const unsigned char* p = (const unsigned char*)b; *p && k + 1 < n; p++) {
        if (*p < 0x20 || strchr("\\/:*?\"<>|", *p)) continue;
        out[k++] = (char)*p;
    }
    out[k] = 0;
    // 截断时别切断 UTF-8 多字节。/ Do not cut a UTF-8 sequence when truncated.
    while (k > 0 && ((unsigned char)out[k - 1] & 0xC0) == 0x80) k--;
    if (k > 0 && ((unsigned char)out[k - 1] & 0x80)) {
        // 补回完整的末字符或去掉残缺的首字节。/ Keep a complete last char or drop a dangling lead byte.
        const unsigned char lead = (unsigned char)out[k - 1];
        const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        if (strlen(out) - (k - 1) < need) out[k - 1] = 0;
    }
}

static bool ext_ok(const char* name) {
    const char* e = strrchr(name, '.');
    return e && (!strcasecmp(e, ".epub") || !strcasecmp(e, ".txt") || !strcasecmp(e, ".pdf") || !strcasecmp(e, ".cbz"));
}

// 丢弃 n 字节，让流保持同步。/ Discard n bytes to keep the stream in sync.
static bool drain(int s, uint64_t n, uint8_t* buf) {
    while (n > 0) {
        const size_t k = n > CHUNK ? CHUNK : (size_t)n;
        if (!recv_all(s, buf, k)) return false;
        n -= k;
    }
    return true;
}

static bool on_send_book(int s, const cJSON* p, uint8_t* buf) {
    const cJSON* lp = cJSON_GetObjectItem(p, "lpath");
    const cJSON* ln = cJSON_GetObjectItem(p, "length");
    const bool want_ok = cJSON_IsTrue(cJSON_GetObjectItem(p, "wantsSendOkToSendbook"));
    const cJSON* md = cJSON_GetObjectItem(p, "metadata");
    const cJSON* title = cJSON_GetObjectItem(md, "title");
    const cJSON* tb = cJSON_GetObjectItem(p, "thisBook");
    const cJSON* tt = cJSON_GetObjectItem(p, "totalBooks");
    if (!cJSON_IsString(lp) || !cJSON_IsNumber(ln) || ln->valuedouble < 0) return false;
    const uint64_t len = (uint64_t)ln->valuedouble;
    char name[128];
    safe_name(lp->valuestring, name, sizeof(name));
    ST_SET({
        snprintf(s_st.book, sizeof(s_st.book), "%.95s", cJSON_IsString(title) ? title->valuestring : name);
        s_st.pct = 0;
        s_st.this_book = cJSON_IsNumber(tb) ? tb->valueint + 1 : 0;
        s_st.total_books = cJSON_IsNumber(tt) ? tt->valueint : 0;
        s_st.state = AJ_CAL_RECEIVING;
    });
    // 能不能收：格式、空间、内置存储单文件上限。/ Can we take it: format, free space, flash file limit.
    book_store_root_t root;
    const char* reject = NULL;
    if (!name[0] || !ext_ok(name)) reject = "AJie 不支持这个格式";
    else if (book_store_upload_root(&root) != ESP_OK) reject = "AJie 的存储不可用";
    else if (len + 64 * 1024 > book_store_free_bytes(&root)) reject = "AJie 空间不足";
    else if (len > book_store_file_limit(&root)) reject = "文件太大（没有 TF 卡时单本有上限）";
    if (want_ok) {
        if (reject) {
            cJSON* e = cJSON_CreateObject();
            cJSON_AddStringToObject(e, "message", reject);
            set_state(AJ_CAL_CONNECTED, reject);
            return send_msg(s, OP_ERROR, e);
        }
        cJSON* r = cJSON_CreateObject();
        cJSON_AddStringToObject(r, "lpath", lp->valuestring);
        if (!send_msg(s, OP_OK, r)) return false;
    } else if (reject) {
        set_state(AJ_CAL_CONNECTED, reject);
        return drain(s, len, buf);
    }
    char path[BOOK_STORE_PATH_MAX], part[BOOK_STORE_PATH_MAX + 8];
    snprintf(path, sizeof(path), "%s/%s", root.path, name);
    snprintf(part, sizeof(part), "%s.part", path);
    FILE* f = fopen(part, "wb");
    uint64_t done = 0;
    bool wr_ok = f != NULL;
    while (done < len) {
        const size_t k = len - done > CHUNK ? CHUNK : (size_t)(len - done);
        if (!recv_all(s, buf, k)) { if (f) fclose(f); unlink(part); return false; }
        if (wr_ok && fwrite(buf, 1, k, f) != k) wr_ok = false;
        done += k;
        ST_SET(s_st.pct = len ? (int)(done * 100 / len) : 100);
    }
    if (f && fclose(f) != 0) wr_ok = false;
    if (wr_ok) {
        unlink(path);
        wr_ok = rename(part, path) == 0;
    }
    if (!wr_ok) {
        unlink(part);
        set_state(AJ_CAL_CONNECTED, "写入失败");
        return true;
    }
    book_progress_forget(path);  // 让书库重扫这个文件 / Let the library rescan this file
    s_new++;
    ST_SET({ s_st.received++; s_st.pct = 100; s_st.state = AJ_CAL_CONNECTED; s_st.msg[0] = 0; });
    ESP_LOGI(TAG, "received %s (%llu bytes)", path, (unsigned long long)len);
    return true;
}

static void space(cJSON* r, bool free_space) {
    book_store_root_t root;
    uint64_t v = 0;
    if (book_store_upload_root(&root) == ESP_OK) {
        if (free_space) v = book_store_free_bytes(&root);
        else {
            uint64_t total = 0, fr = 0;
            if (esp_vfs_fat_info(root.is_flash ? "/flash" : "/sdcard", &total, &fr) == ESP_OK) v = total;
        }
    }
    cJSON_AddNumberToObject(r, free_space ? "free_space_on_device" : "total_space_on_device", (double)v);
}

// 一次连接的消息循环；返回 false 表示断开。/ Message loop for one connection; false means disconnected.
static bool handle(int s, cJSON* msg, uint8_t* buf) {
    const int op = cJSON_GetArrayItem(msg, 0)->valueint;
    const cJSON* p = cJSON_GetArrayItem(msg, 1);
    switch (op) {
        case OP_GET_INITIALIZATION_INFO: return send_msg(s, OP_OK, init_reply(p));
        case OP_GET_DEVICE_INFORMATION: {
            cJSON* r = cJSON_CreateObject();
            cJSON* di = cJSON_AddObjectToObject(r, "device_info");
            cJSON_AddStringToObject(di, "device_store_uuid", device_uuid());
            cJSON_AddStringToObject(di, "device_name", "AJie Pico");
            const char* ver = esp_app_get_description()->version;
            cJSON_AddStringToObject(r, "device_version", ver);
            cJSON_AddStringToObject(r, "version", ver);
            return send_msg(s, OP_OK, r);
        }
        case OP_FREE_SPACE:
        case OP_TOTAL_SPACE: {
            cJSON* r = cJSON_CreateObject();
            space(r, op == OP_FREE_SPACE);
            return send_msg(s, OP_OK, r);
        }
        case OP_GET_BOOK_COUNT: {
            // 不缓存元数据：报 0 本，Calibre 不会来取书目。/ No metadata cache: report 0 books.
            cJSON* r = cJSON_CreateObject();
            cJSON_AddNumberToObject(r, "count", 0);
            cJSON_AddBoolToObject(r, "willStream", true);
            cJSON_AddBoolToObject(r, "willScan", true);
            return send_msg(s, OP_OK, r);
        }
        case OP_SEND_BOOK: return on_send_book(s, p, buf);
        case OP_SEND_BOOKLISTS:
        case OP_SEND_BOOK_METADATA:
        case OP_CALIBRE_BUSY:
        case OP_BOOK_DONE:
            return true;  // 不需回复 / No reply
        case OP_DELETE_BOOK: {
            // 只记下来，不删：设备上删书要用户在书架确认。/ Only noted; deleting needs confirmation on the shelf.
            const cJSON* lps = cJSON_GetObjectItem(p, "lpaths");
            if (!send_msg(s, OP_OK, NULL)) return false;
            const int n = cJSON_IsArray(lps) ? cJSON_GetArraySize(lps) : 0;
            for (int i = 0; i < n; i++) {
                cJSON* r = cJSON_CreateObject();
                cJSON_AddStringToObject(r, "uuid", "");
                if (!send_msg(s, OP_OK, r)) return false;
            }
            s_deletes += n;
            return true;
        }
        case OP_NOOP:
            if (cJSON_GetObjectItem(p, "count") || cJSON_GetObjectItem(p, "priKey")) return true;
            if (cJSON_IsTrue(cJSON_GetObjectItem(p, "ejecting"))) {
                send_msg(s, OP_OK, NULL);
                set_state(AJ_CAL_IDLE, "Calibre 已断开（弹出设备）");
                return false;
            }
            return send_msg(s, OP_OK, NULL);
        case OP_GET_BOOK_FILE_SEGMENT: {
            cJSON* e = cJSON_CreateObject();
            cJSON_AddStringToObject(e, "message", "AJie 只接收书，不回传");
            return send_msg(s, OP_ERROR, e);
        }
        case OP_DISPLAY_MESSAGE: {
            const cJSON* k = cJSON_GetObjectItem(p, "messageKind");
            if (cJSON_IsNumber(k) && k->valueint == 1) set_state(AJ_CAL_FAILED, "Calibre 密码不对：在传书网页「系统功能」里填写");
            return send_msg(s, OP_OK, NULL);
        }
        default: return send_msg(s, OP_OK, NULL);
    }
}

static void worker(void* arg) {
    (void)arg;
    uint8_t* buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    while (!s_quit && buf) {
        uint32_t ip = 0;
        uint16_t port = 0;
        char name[48] = "";
        set_state(AJ_CAL_SEARCHING, NULL);
        const bool have = manual_addr(&ip, &port, name, sizeof(name)) || discover(&ip, &port, name, sizeof(name));
        if (!have) {
            for (int i = 0; i < 20 && !s_quit; i++) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        ST_SET(snprintf(s_st.server, sizeof(s_st.server), "%s", name));
        set_state(AJ_CAL_CONNECTING, NULL);
        const int s = tcp_connect(ip, port);
        if (s < 0) {
            set_state(AJ_CAL_SEARCHING, "连不上 Calibre，重试中");
            for (int i = 0; i < 30 && !s_quit; i++) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        s_sock = s;
        set_state(AJ_CAL_CONNECTED, NULL);
        ESP_LOGI(TAG, "connected to %s:%u", name, port);
        bool alive = true;
        while (alive && !s_quit) {
            cJSON* m = recv_msg(s);
            if (!m) break;
            alive = handle(s, m, buf);
            cJSON_Delete(m);
        }
        s_sock = -1;
        close(s);
        if (!s_quit) {
            aj_cal_status_t st;
            ajie_calibre_status(&st);
            if (st.state != AJ_CAL_FAILED) set_state(AJ_CAL_SEARCHING, "Calibre 已断开，等待重新连接");
            for (int i = 0; i < 30 && !s_quit; i++) vTaskDelay(pdMS_TO_TICKS(100));
            if (st.state == AJ_CAL_FAILED) break;  // 密码错就别反复连 / Stop retrying on a wrong password
        }
    }
    free(buf);
    s_task = NULL;
    vTaskDelete(NULL);
}

bool ajie_calibre_start(void) {
    if (s_task) return false;
    s_quit = false;
    ST_SET({ memset(&s_st, 0, sizeof(s_st)); s_st.state = AJ_CAL_SEARCHING; });
    if (xTaskCreatePinnedToCore(worker, "ajie_cal", 6144, NULL, 4, &s_task, 1) != pdPASS) {
        s_task = NULL;
        set_state(AJ_CAL_FAILED, "内存不足");
        return false;
    }
    return true;
}

void ajie_calibre_stop(void) {
    s_quit = true;
    // 正在发送时 shutdown 让阻塞的 send 立刻返回。/ shutdown makes a blocked send return at once.
    if (s_sock >= 0) shutdown(s_sock, SHUT_RDWR);
    for (int i = 0; i < 60 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(50));
    if (!s_task) set_state(AJ_CAL_IDLE, NULL);
}
