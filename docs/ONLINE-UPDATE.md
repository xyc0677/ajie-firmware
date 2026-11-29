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
  "app":    { "url": "https://…/AJie-0.12.0-app.bin",    "sha256": "…", "size": 3323680 },
  "assets": { "url": "https://…/AJie-0.12.0-assets.bin", "sha256": "…", "size": 2383872, "tag": "0.12.0" }
}
```

`min_version`：低于它的设备不能在线升级（要用网页安装或 USB 刷机）。`notes` 不超过 2048 字节（设备端上限）。`assets.tag` 与设备里资源镜像的版本不同才会下载资源镜像。

可选字段 `"bootloader_changed": true`（`tools/make_update_manifest.py --bootloader-changed`）：这个版本的引导程序（bootloader）有变化。在线更新只写程序和资源，带不上引导程序，所以设备在“发现新版本”页和确认页里会提示“引导程序有更新，需用网页安装重刷”。
Optional field `"bootloader_changed": true`: the bootloader changed in this version. The online update writes only the app and assets, so the device shows a notice that a web-install reflash is needed to get the new bootloader.

## 发新版（只在本地生成，上传由发布步骤另做）

```bash
idf.py build && tools/pack_dist.sh        # dist/AJie-x.y.z-*.bin
tools/make_update_manifest.py             # dist/update.json（notes 取 docs/CHANGELOG.md 该版本的中文条目）
```

把 `dist/AJie-x.y.z-app.bin`、`AJie-x.y.z-assets.bin` 放到站点 `static/ajie/firmware/`，把 `dist/update.json` 放到 `static/ajie/update.json`（与现有网页安装的发布一起做）。

## 本地验证

```bash
tools/serve_update_test.sh        # 本机起 HTTP 服务并生成指向本机的清单，打印“更新清单地址”
```

设备和电脑在同一 Wi-Fi；设备要是比清单更旧的版本（比如用 USB 刷着 0.11.0）。在设备的传书网页“设备 → 设置 → 固件更新”里把“更新清单地址”填成脚本打印的地址，再到设备“设置 → 固件更新”点“检查更新”，看更新说明、点“立即更新”走完整流程。测完在同一处把地址改回 `https://veradroid.wenjin.jp/static/ajie/update.json`。
