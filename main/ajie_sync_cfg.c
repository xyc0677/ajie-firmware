/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 同步与书源配置。见 ajie_sync_cfg.h。/ AJie sync and book-source settings. See ajie_sync_cfg.h.
 */
#include "ajie_sync_cfg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_httpx.h"
#include "esp_rom_md5.h"
#include "nvs.h"

#define NS "ajsync"

typedef struct { const char* url; const char* user; const char* pass; const char* web_pass; const char* group; const char* name; } src_keys_t;

static const src_keys_t k_src[AJ_SRC_COUNT] = {
    [AJ_SRC_KOSYNC] = { "ks_url", "ks_user", "ks_key", "ks_pass", "KOReader 进度同步", "" },
    [AJ_SRC_OPDS1] = { "o1_url", "o1_user", "o1_pass", "o1_pass", "OPDS 书库", "书库 1 " },
    [AJ_SRC_OPDS2] = { "o2_url", "o2_user", "o2_pass", "o2_pass", "OPDS 书库", "书库 2 " },
    [AJ_SRC_DAV] = { "dv_url", "dv_user", "dv_pass", "dv_pass", "WebDAV", "" },
};

static void get_str(nvs_handle_t h, const char* key, char* out, size_t cap) {
    size_t n = cap;
    if (nvs_get_str(h, key, out, &n) != ESP_OK) out[0] = 0;
}

static int get_u8(const char* key, int dflt) {
    nvs_handle_t h;
    uint8_t v = (uint8_t)dflt;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, key, &v); nvs_close(h); }
    return v;
}

static esp_err_t set_u8(const char* key, int v) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, key, (uint8_t)v);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t set_str(const char* key, const char* v) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = v[0] ? nvs_set_str(h, key, v) : nvs_erase_key(h, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

bool ajie_sync_cfg_get(aj_src_t src, aj_src_cfg_t* out) {
    memset(out, 0, sizeof(*out));
    if (src >= AJ_SRC_COUNT) return false;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        get_str(h, k_src[src].url, out->url, sizeof(out->url));
        get_str(h, k_src[src].user, out->user, sizeof(out->user));
        get_str(h, k_src[src].pass, out->pass, sizeof(out->pass));
        nvs_close(h);
    }
    if (src == AJ_SRC_KOSYNC) {
        if (!out->url[0]) snprintf(out->url, sizeof(out->url), "%s", AJ_KOSYNC_DEFAULT_URL);
        size_t n = strlen(out->url);
        while (n && out->url[n - 1] == '/') out->url[--n] = 0;  // 去掉结尾斜杠 / Drop trailing slashes
        return out->user[0] && out->pass[0];
    }
    return out->url[0] != 0;
}

void ajie_sync_cfg_label(aj_src_t src, char* out, size_t cap) {
    aj_src_cfg_t c;
    bool ok = ajie_sync_cfg_get(src, &c);
    if (!ok) { snprintf(out, cap, "未设置"); return; }
    if (src == AJ_SRC_KOSYNC) { snprintf(out, cap, "%s", c.user); return; }
    ajx_host(c.url, out, cap);
}

bool ajie_kosync_enabled(void) { return get_u8("ks_on", 0) != 0; }
void ajie_kosync_set_enabled(bool on) { set_u8("ks_on", on); }
bool ajie_kosync_auto(void) { return get_u8("ks_auto", 1) != 0; }
void ajie_kosync_set_auto(bool on) { set_u8("ks_auto", on); }
int ajie_kosync_id_mode(void) { return get_u8("ks_id", 0) ? 1 : 0; }
int ajie_kosync_conflict_mode(void) { int v = get_u8("ks_cf", 0); return v >= 0 && v <= 2 ? v : 0; }
void ajie_kosync_set_conflict_mode(int mode) { if (mode >= 0 && mode <= 2) set_u8("ks_cf", mode); }

void ajie_dav_backup_dir(char* out, size_t cap) {
    nvs_handle_t h;
    out[0] = 0;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { get_str(h, "dv_dir", out, cap); nvs_close(h); }
    if (!out[0]) snprintf(out, cap, "AJie");
}

void ajie_md5_hex(const void* data, size_t len, char out[33]) {
    md5_context_t c;
    uint8_t d[16];
    esp_rom_md5_init(&c);
    esp_rom_md5_update(&c, data, (uint32_t)len);
    esp_rom_md5_final(d, &c);
    for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
}

/* ---- 预设 / Presets ---- */

// 预设：fixed 为固定地址；fmt 为带主机（和用户名）的地址格式，从已填地址里取主机套进去；hint 是地址框的占位提示。
// Presets: `fixed` is a fixed address; `fmt` builds one from the host (and user) of the current address;
// `hint` is the address placeholder.
typedef struct {
    const char* label;
    const char* fixed;
    const char* fmt;
    const char* hint;
    const char* desc;
    bool public_lib;  ///< 公开书库：选中时清空账号密码，免得发给第三方 / Public: clear credentials so they are not sent
} preset_t;

static const preset_t k_dav_pre[] = {
    { "自定义", NULL, NULL, "https://dav.example.com/books/",
      "任意 WebDAV 服务；目录地址以 / 结尾。", false },
    { "坚果云", "https://dav.jianguoyun.com/dav/", NULL, "https://dav.jianguoyun.com/dav/",
      "用户名填坚果云登录邮箱；密码填应用密码（网页版右上角账户信息 → 安全选项 → 第三方应用管理 → 添加应用"
      "密码），不是登录密码。免费版每 30 分钟最多 600 次请求，每个目录最多列出 750 项。", false },
    { "Alist / OpenList", NULL, "http://%s:5244/dav/", "http://NAS地址:5244/dav/",
      "百度网盘、阿里云盘、115、夸克等先在 Alist / OpenList 里挂载，再用它的 WebDAV 地址；用户名密码是 Alist 的"
      "账号（需开启 WebDAV 读取权限）。百度网盘等存储的 WebDAV 策略请选“本地代理”。", false },
    { "Nextcloud", NULL, "https://%s/remote.php/dav/files/%s/", "https://服务器/remote.php/dav/files/用户名/",
      "先填用户名再选预设可自动补全地址；密码用 设置 → 安全 → 设备与会话 里生成的应用密码。", false },
    { "群晖 NAS", NULL, "https://%s:5006/", "https://NAS地址:5006/共享文件夹/",
      "套件中心安装 WebDAV Server 并启用 HTTPS（端口 5006），用 DSM 账号登录；地址后面接共享文件夹名。", false },
};

static const preset_t k_opds_pre[] = {
    { "自定义", NULL, NULL, "http://192.168.1.10:8083/opds",
      "填任意 OPDS 目录地址，如 calibre-web、calibre 内容服务器、Kavita、Komga。", false },
    { "Project Gutenberg", "https://www.gutenberg.org/ebooks/search.opds/", NULL, "https://www.gutenberg.org/ebooks/search.opds/",
      "古登堡计划：7 万多本公版电子书（以英文为主），免费、无需账号，支持搜索。", true },
    { "Standard Ebooks", "https://standardebooks.org/feeds/opds", NULL, "https://standardebooks.org/feeds/opds",
      "精校排版的公版英文书。OPDS 目录只对 Patrons Circle 会员开放：用户名填会员邮箱，密码留空。", false },
    { "calibre-web", NULL, "http://%s:8083/opds", "http://电脑或NAS地址:8083/opds",
      "填 calibre-web 的账号密码；需在 calibre-web 设置里开启 OPDS。", false },
    { "calibre 内容服务器", NULL, "http://%s:8080/opds", "http://电脑地址:8080/opds",
      "calibre → 连接/共享 → 启动内容服务器；设了用户才需要填账号。", false },
};

#define N_DAV_PRE ((int)(sizeof(k_dav_pre) / sizeof(k_dav_pre[0])))
#define N_OPDS_PRE ((int)(sizeof(k_opds_pre) / sizeof(k_opds_pre[0])))

static const char* pre_key(aj_src_t s) { return s == AJ_SRC_DAV ? "dv_pre" : s == AJ_SRC_OPDS1 ? "o1_pre" : "o2_pre"; }

static const preset_t* presets(aj_src_t s, int* n) {
    *n = s == AJ_SRC_DAV ? N_DAV_PRE : N_OPDS_PRE;
    return s == AJ_SRC_DAV ? k_dav_pre : k_opds_pre;
}

static int preset_of(aj_src_t s) {
    int n;
    presets(s, &n);
    int v = get_u8(pre_key(s), 0);
    return v < n ? v : 0;
}

// 选预设：固定地址直接写；格式地址从当前地址取主机（去掉端口），取不到就清空地址让占位提示说明格式。
// Apply a preset: write a fixed address; for a format take the host (without port) from the current address,
// or clear the address so the placeholder shows the format.
static void apply_preset(aj_src_t s, int v) {
    int n;
    const preset_t* p = presets(s, &n);
    if (v < 0 || v >= n) return;
    set_u8(pre_key(s), v);
    if (v == 0) return;
    aj_src_cfg_t* c = malloc(sizeof(*c));
    if (!c) return;
    ajie_sync_cfg_get(s, c);
    char host[96], url[AJ_SYNC_URL_MAX + 1] = "";
    ajx_host(c->url, host, sizeof(host));
    char* colon = strrchr(host, ':');
    if (colon && !strchr(host, ']')) *colon = 0;
    // 别把固定预设的主机（坚果云、古登堡…）当成自己的 NAS。/ Do not reuse a fixed preset's host as a NAS.
    for (int k = 0; k < N_DAV_PRE + N_OPDS_PRE; k++) {
        const preset_t* q = k < N_DAV_PRE ? &k_dav_pre[k] : &k_opds_pre[k - N_DAV_PRE];
        char fh[96];
        if (q->fixed && (ajx_host(q->fixed, fh, sizeof(fh)), !strcmp(fh, host))) host[0] = 0;
    }
    if (p[v].fixed) snprintf(url, sizeof(url), "%s", p[v].fixed);
    else if (p[v].fmt && host[0]) {
        snprintf(url, sizeof(url), p[v].fmt, host, c->user);  // 多余的参数无害 / Extra arguments are harmless
        if (strstr(p[v].fmt, "files/") && !c->user[0]) url[0] = 0;  // Nextcloud 需要用户名 / Nextcloud needs the user
    }
    set_str(k_src[s].url, url);
    if (p[v].public_lib) { set_str(k_src[s].user, ""); set_str(k_src[s].pass, ""); }
    else if (s != AJ_SRC_DAV && v == 2) set_str(k_src[s].pass, "");  // Standard Ebooks：密码留空 / blank password
    memset(c, 0, sizeof(*c));
    free(c);
}

/* ---- 传书网页设置项 / Transfer-page setting items ---- */

static cJSON* add_item(cJSON* arr, const char* key, const char* label, const char* group, const char* type) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddStringToObject(o, "label", label);
    cJSON_AddStringToObject(o, "group", group);
    cJSON_AddStringToObject(o, "type", type);
    cJSON_AddItemToArray(arr, o);
    return o;
}

static void add_text(cJSON* arr, const char* key, const char* label, const char* group, const char* value,
                     const char* placeholder, int max, bool secret) {
    cJSON* o = add_item(arr, key, label, group, "text");
    cJSON_AddStringToObject(o, "value", secret ? "" : value);
    cJSON_AddStringToObject(o, "placeholder", secret ? (value[0] ? "已设置，重新输入可修改" : "未设置") : placeholder);
    cJSON_AddNumberToObject(o, "maxlength", max);
    if (secret) cJSON_AddBoolToObject(o, "secret", true);
}

void ajie_sync_settings_items(cJSON* a) {
    aj_src_cfg_t* c = malloc(sizeof(aj_src_cfg_t));
    if (!c) return;
    char label[48];
    const char* g = k_src[AJ_SRC_KOSYNC].group;
    cJSON_AddBoolToObject(add_item(a, "ks_on", "开启进度同步", g, "bool"), "value", ajie_kosync_enabled());
    cJSON_AddBoolToObject(add_item(a, "ks_auto", "开书拉取，合书上传", g, "bool"), "value", ajie_kosync_auto());
    ajie_sync_cfg_get(AJ_SRC_KOSYNC, c);
    nvs_handle_t h;
    char raw[AJ_SYNC_URL_MAX + 1] = "";
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { get_str(h, "ks_url", raw, sizeof(raw)); nvs_close(h); }
    add_text(a, "ks_url", "服务器", g, raw, AJ_KOSYNC_DEFAULT_URL, AJ_SYNC_URL_MAX, false);
    add_text(a, "ks_user", "用户名", g, c->user, "", AJ_SYNC_USER_MAX, false);
    add_text(a, "ks_pass", "密码", g, c->pass, "", AJ_SYNC_PASS_MAX, true);
    static const int idv[] = { 0, 1 };
    static const char* const idl[] = { "文件内容", "文件名" };
    cJSON* id = add_item(a, "ks_id", "书籍标识", g, "enum");
    cJSON_AddNumberToObject(id, "value", ajie_kosync_id_mode());
    cJSON* opts = cJSON_AddArrayToObject(id, "options");
    for (int i = 0; i < 2; i++) {
        cJSON* x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "value", idv[i]);
        cJSON_AddStringToObject(x, "label", idl[i]);
        cJSON_AddItemToArray(opts, x);
    }
    {
        static const char* const cfl[] = { "询问", "自动跳转", "忽略" };
        cJSON* cf = add_item(a, "ks_cf", "其他设备进度更新时", g, "enum");
        cJSON_AddNumberToObject(cf, "value", ajie_kosync_conflict_mode());
        cJSON* co = cJSON_AddArrayToObject(cf, "options");
        for (int i = 0; i < 3; i++) {
            cJSON* x = cJSON_CreateObject();
            cJSON_AddNumberToObject(x, "value", i);
            cJSON_AddStringToObject(x, "label", cfl[i]);
            cJSON_AddItemToArray(co, x);
        }
    }
    for (int s = AJ_SRC_OPDS1; s <= AJ_SRC_DAV; s++) {
        ajie_sync_cfg_get((aj_src_t)s, c);
        g = k_src[s].group;
        // 预设下拉：选了自动填地址并刷新网页；说明写在 desc。/ Preset select: fills the address and reloads; help in desc.
        int np;
        const preset_t* pp = presets((aj_src_t)s, &np);
        const int pv = preset_of((aj_src_t)s);
        snprintf(label, sizeof(label), "%s%s", k_src[s].name, s == AJ_SRC_DAV ? "网盘预设" : "书库预设");
        cJSON* pre = add_item(a, pre_key((aj_src_t)s), label, g, "enum");
        cJSON_AddNumberToObject(pre, "value", pv);
        cJSON_AddStringToObject(pre, "desc", pp[pv].desc);
        cJSON_AddBoolToObject(pre, "reload", true);
        cJSON* po = cJSON_AddArrayToObject(pre, "options");
        for (int i = 0; i < np; i++) {
            cJSON* x = cJSON_CreateObject();
            cJSON_AddNumberToObject(x, "value", i);
            cJSON_AddStringToObject(x, "label", pp[i].label);
            cJSON_AddItemToArray(po, x);
        }
        snprintf(label, sizeof(label), "%s地址", k_src[s].name);
        add_text(a, k_src[s].url, label, g, c->url, pp[pv].hint, AJ_SYNC_URL_MAX, false);
        snprintf(label, sizeof(label), "%s用户名", k_src[s].name);
        add_text(a, k_src[s].user, label, g, c->user, "", AJ_SYNC_USER_MAX, false);
        snprintf(label, sizeof(label), "%s密码", k_src[s].name);
        add_text(a, k_src[s].web_pass, label, g, c->pass, "", AJ_SYNC_PASS_MAX, true);
    }
    char dir[64];
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { dir[0] = 0; get_str(h, "dv_dir", dir, sizeof(dir)); nvs_close(h); }
    else dir[0] = 0;
    add_text(a, "dv_dir", "备份目录", "WebDAV", dir, "AJie", 60, false);
    memset(c, 0, sizeof(*c));
    free(c);
}

static bool text_ok(const char* s, size_t max) {
    size_t n = strlen(s);
    if (n > max) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

static bool url_ok(const char* s) {
    if (!s[0]) return true;
    if (strncmp(s, "http://", 7) && strncmp(s, "https://", 8)) return false;
    for (const char* p = s; *p; p++) if (*p == ' ') return false;
    return text_ok(s, AJ_SYNC_URL_MAX);
}

static cJSON* str_item(cJSON* root, const char* k) {
    cJSON* x = cJSON_GetObjectItem(root, k);
    return cJSON_IsString(x) ? x : NULL;
}

esp_err_t ajie_sync_settings_apply(cJSON* root) {
    esp_err_t err = ESP_OK;
    cJSON* x;
    if ((x = cJSON_GetObjectItem(root, "ks_on")) && cJSON_IsBool(x)) ajie_kosync_set_enabled(cJSON_IsTrue(x));
    if ((x = cJSON_GetObjectItem(root, "ks_auto")) && cJSON_IsBool(x)) ajie_kosync_set_auto(cJSON_IsTrue(x));
    if ((x = cJSON_GetObjectItem(root, "ks_id")) && cJSON_IsNumber(x)) {
        if (x->valueint != 0 && x->valueint != 1) err = ESP_ERR_INVALID_ARG;
        else set_u8("ks_id", x->valueint);
    }
    if ((x = cJSON_GetObjectItem(root, "ks_cf")) && cJSON_IsNumber(x)) {
        if (x->valueint < 0 || x->valueint > 2) err = ESP_ERR_INVALID_ARG;
        else set_u8("ks_cf", x->valueint);
    }
    // 预设先于地址处理：同一次提交里明确给的地址优先。/ Presets before addresses: an explicit address in the same post wins.
    for (int s = AJ_SRC_OPDS1; s <= AJ_SRC_DAV; s++) {
        if ((x = cJSON_GetObjectItem(root, pre_key((aj_src_t)s))) && cJSON_IsNumber(x)) {
            int n;
            presets((aj_src_t)s, &n);
            if (x->valueint < 0 || x->valueint >= n) err = ESP_ERR_INVALID_ARG;
            else apply_preset((aj_src_t)s, x->valueint);
        }
    }
    for (int s = 0; s < AJ_SRC_COUNT; s++) {
        if ((x = str_item(root, k_src[s].url))) {
            if (!url_ok(x->valuestring)) err = ESP_ERR_INVALID_ARG;
            else set_str(k_src[s].url, x->valuestring);
        }
        if ((x = str_item(root, k_src[s].user))) {
            if (!text_ok(x->valuestring, AJ_SYNC_USER_MAX)) err = ESP_ERR_INVALID_ARG;
            else set_str(k_src[s].user, x->valuestring);
        }
        if ((x = str_item(root, k_src[s].web_pass))) {
            if (!text_ok(x->valuestring, AJ_SYNC_PASS_MAX)) err = ESP_ERR_INVALID_ARG;
            else if (s == AJ_SRC_KOSYNC && x->valuestring[0]) {
                // KOReader 协议传的是密码 MD5，只存 MD5。/ The KOReader protocol sends the password MD5; store only that.
                char md5[33];
                ajie_md5_hex(x->valuestring, strlen(x->valuestring), md5);
                set_str(k_src[s].pass, md5);
            } else set_str(k_src[s].pass, x->valuestring);
        }
    }
    if ((x = str_item(root, "dv_dir"))) {
        const char* v = x->valuestring;
        while (*v == '/') v++;
        if (!text_ok(v, 60) || strstr(v, "..")) err = ESP_ERR_INVALID_ARG;
        else set_str("dv_dir", v);
    }
    return err;
}
