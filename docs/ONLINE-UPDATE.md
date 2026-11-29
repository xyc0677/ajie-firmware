# AJie 在线更新

## 用户看到的流程

1. 设备联网时每天自动检查一次（`https://veradroid.wenjin.jp/static/ajie/update.json`，出厂默认；设置或传书网页里可改，清空 = 不检查）。
2. 有新版本：首页顶部出现“发现新固件 vX”，设置里“固件更新”显示“有新版本”。
3. 点进“固件更新”：显示版本号、发布日期、更新内容（上下滑动翻页），三个选择：
   - **立即更新**：先出确认页（约 2~5 分钟、保持通电和 Wi-Fi、失败自动保留旧固件、书与设置不动），再点“开始升级”才下载；电量低于 30% 且没接电源时拒绝。
   - **暂不更新**：返回，下次仍会提示。
   - **跳过此版本**：记住这个版本号，首页和设置不再提示它；更高的新版本出现时照常提示。
4. 下载程序阶段可“取消下载”（旧固件不动）；程序和资源镜像都做 sha256 校验，通过后才切换启动分区并重启；新固件起不来由 bootloader 回滚。
5. 重启后的第一次回到首页，提示“已更新到 vX”（若被回滚则提示“更新未生效，仍是 vX”）。

## 清单格式（`update.json`）

```json
{
  "version": "0.12.0",
  "min_version": "0.9.0",
  "published": "2026-11-29",
  "notes": "· 条目一\n· 条目二",
  "app":    { "url": "https://…/AJie-0.12.0-app.bin",    "sha256": "…", "size": 3323680,
              "mirrors": ["https://…/AJie-0.12.0-app.bin"] },
  "assets": { "url": "https://…/AJie-0.12.0-assets.bin", "sha256": "…", "size": 2383872, "tag": "0.12.0",
              "mirrors": ["https://…/AJie-0.12.0-assets.bin"] }
}
```

`min_version`：低于它的设备不能在线升级（要用网页安装或 USB 刷机）。`notes` 不超过 2048 字节（设备端上限）。`assets.tag` 与设备里资源镜像的版本不同才会下载资源镜像。

可选字段 `"bootloader_changed": true`（`tools/make_update_manifest.py --bootloader-changed`）：这个版本的引导程序（bootloader）有变化。在线更新只写程序和资源，带不上引导程序，所以设备在“发现新版本”页和确认页里会提示“引导程序有更新，需用网页安装重刷”。
Optional field `"bootloader_changed": true`: the bootloader changed in this version. The online update writes only the app and assets, so the device shows a notice that a web-install reflash is needed to get the new bootloader.

## 镜像回退（国内网络）

官网在 Cloudflare 后面，国内常常慢或断，所以设备有两层回退，都只在出厂默认清单地址下生效（用户自己填的地址不加备用）：

1. **清单**：官网的 `update.json` 取不到（连接失败、超时、HTTP 非 200、返回的不是 JSON，比如被拦截页）时，依次试
   `https://cdn.jsdmirror.com/gh/xyc0677/ajie-firmware-dist@main/update.json` 和
   `https://gcore.jsdelivr.net/gh/xyc0677/ajie-firmware-dist@main/update.json`。界面上显示“正在换用镜像…”，全部失败时写明“已试 N 个来源”。
2. **固件下载**：清单里 `app` / `assets` 各可带 `"mirrors": [...]`（最多 3 个，只收 http(s)、与主地址和彼此不重复的）。主地址下载失败（连接、
   超时、HTTP 错误、sha256 不符）就按顺序换镜像，**每个来源只试一次**，每个来源最多用 5 分钟（程序）/ 4 分钟（资源镜像）；没有断点续传，换源从头下。
   用户取消和内存不足不再换源。程序和资源镜像仍然都做 sha256 校验，校验值来自清单，镜像来源不会降低安全性（镜像给错内容只会校验失败）。

设备的 HTTPS 用 ESP-IDF 完整证书包（`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`，145 个根证书）。2026-11-29 逐个核对过各主机的证书链顶端根证书都在包里：
官网（ISRG Root X1）、cdn.jsdmirror.com（DigiCert Global Root）、gcore.jsdelivr.net 与 cdn.jsdelivr.net（USERTrust）、fastly.jsdelivr.net（GlobalSign R3）。

代码：来源选择逻辑在 `main/ajie_update_src.c`（不依赖 ESP-IDF，主机可测），下载与安装在 `main/ajie_update.c`。主机测试：`tools/run_ajie_update_host_test.sh`
（备用清单、mirrors 解析、重试顺序、本地 HTTP 模拟“主地址 500 / 超时 / 返回非 JSON → 镜像成功”、清单生成器的 mirrors 字段）。真机上的 HTTPS 下载路径没有主机测试，
要靠下面的“本地验证”。

## 发新版（只在本地生成，上传由发布步骤另做）

```bash
idf.py build && tools/pack_dist.sh        # dist/AJie-x.y.z-*.bin
tools/make_update_manifest.py             # dist/update.json（notes 取 docs/CHANGELOG.md 该版本的中文条目）
```

默认会在清单里写两个镜像入口（路径带版本标签 `v<ver>`）；`--mirror-base URL` 可重复指定别的前缀，`--no-mirrors` 不写。

把 `dist/AJie-x.y.z-app.bin`、`AJie-x.y.z-assets.bin` 放到站点 `static/ajie/firmware/`，把 `dist/update.json` 放到 `static/ajie/update.json`（与现有网页安装的发布一起做）。

**发布时还要同时做的（镜像）**——设备的备用清单和 `mirrors` 都指向 GitHub 仓库 `xyc0677/ajie-firmware-dist`，不推上去镜像就是空的：

1. 在该仓库放入本版本的 `AJie-x.y.z-{bootloader,partition-table,app,otadata,assets}.bin` 和 `SHA256SUMS`，**以及 `dist/update.json`**（备用清单读的是 `@main/update.json`），提交到 `main`，再打标签 `vx.y.z` 并推送（`mirrors` 的路径用 `@vx.y.z`）。
2. jsDelivr 对 `@main` 有缓存（默认约 12 小时）：推送后立刻清缓存，否则国内设备会读到旧清单：
   ```bash
   curl -s https://purge.jsdelivr.net/gh/xyc0677/ajie-firmware-dist@main/update.json
   ```
   带标签的路径第一次访问时才生成，不需要清；如果同一个标签重推过，要对该路径也 purge。
3. 官网网页安装的镜像清单（`static/ajie/manifest-mirror-a.json`、`manifest-mirror-b.json`）也要把版本号和路径里的 `@vx.y.z` 换成新版本。
4. 发布后自检：`curl -s https://cdn.jsdmirror.com/gh/xyc0677/ajie-firmware-dist@main/update.json | python3 -m json.tool | head`，版本应是新版本。

## 本地验证

```bash
tools/serve_update_test.sh        # 本机起 HTTP 服务并生成指向本机的清单，打印“更新清单地址”
```

设备和电脑在同一 Wi-Fi；设备要是比清单更旧的版本（比如用 USB 刷着 0.11.0）。在设备的传书网页“设备 → 设置 → 固件更新”里把“更新清单地址”填成脚本打印的地址，再到设备“设置 → 固件更新”点“检查更新”，看更新说明、点“立即更新”走完整流程。测完在同一处把地址改回 `https://veradroid.wenjin.jp/static/ajie/update.json`。（`serve_update_test.sh` 生成的清单不带镜像，因为自定义地址本来就没有备用清单，这样才能单独测主地址的下载。想在真机上测镜像回退：用默认地址，临时把官网 `update.json` 里的主 `url` 改成一个不存在的地址再检查和更新，设备应显示“正在换用镜像…”并从镜像完成；测完改回。）
