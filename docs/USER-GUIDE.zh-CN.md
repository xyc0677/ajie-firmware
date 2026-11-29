# AJie 使用说明（中文）

> 概览见 [README.zh-CN.md](../README.zh-CN.md)；来源与许可见 [THIRD_PARTY.md](../THIRD_PARTY.md)。

AJie 是给小纸 Pico（Read Pico，ESP32-S3 + 4.7 寸 16 级灰墨水屏）做的阅读固件。驱动、阅读器和传书底层沿用官方出厂固件（[MindReset/read_pico_firmware](https://github.com/MindReset/read_pico_firmware)，Apache-2.0），界面和功能是 AJie 自己的；微信读书协议移植自 [CrossMux](https://github.com/0x1abin/crossmux)（MIT）。

## 功能

**首页**
- 时钟三种样式：大字数字、指针表盘、日历。
- 继续阅读卡片：封面、书名、作者、进度。
- 一个可选小组件：阅读概览（统计 + 热力图）、月历、今日诗词、最近阅读。
- 底部入口：书架、微信读书、传书、设置。
- 往右滑进小组件页，往左滑进书架。

**小组件页**：表盘时钟、阅读统计、20 周热力图、今日诗词；上滑是月历和最近 7 天柱状图。点统计类组件进统计页。

**阅读统计**：翻页时自动记录，按天保存最近 53 周。统计页有今日时长、本周 / 本月 / 累计时长、读书天数、连续天数、最近 7 天柱状图、半年热力图、翻页次数、读完本数。按天统计需要先对过时（传书或微信读书联网一次即可）。

**书架**：3×3 封面网格，EPUB 自动取封面并缓存到 TF 卡，没有封面的书生成灰阶封面；按最近或书名排序，左右滑翻页，点封面直接开书。

**微信读书**：首次进入有风险说明；扫码登录；云端书架（带封面和云端进度）；整本下载成 EPUB 放进本机书架，离线阅读；云端和本机之间同步进度。只能读账号已购或会员可读的章节。

**屏保**（锁屏画面）：书籍封面 / 日期诗文 / 我的图片（TF 卡 `screensaver` 文件夹随机一张）/ 经典 / 阅读足迹（统计 + 方块热力格）/ 保留当前页 / 老黄历 / 日历页（撕页日历 + 月历，读过书的日子打点）/ 方块拼贴（每次锁屏随机的几何方块 + 日期卡）。统一的方块风格：顶部 AJ 字块、标签和日期，底部黑色锁屏条带方块电量；只显示日期不显示时刻（锁屏只画一次）。

**设置**：显示（时钟样式、首页组件、屏保、整屏刷新）、阅读（字体、正文字号、晃动翻页）、电源（自动休眠、休眠方式、拿起唤醒）、网络与账号（Wi-Fi、传书、自动对时、微信读书、退出登录）、阅读统计（查看、清空）、存储（存储卡、清理封面缓存）、系统（关于本机、设备自检、恢复默认）。上下滑分页；清空、退出、恢复默认要连点两次。

**传书网页**（手机浏览器打开设备显示的地址）：书籍上传（拖放、多选、逐个进度）、搜索、排序、下载、改名、删除；屏保图片在浏览器里裁剪成竖屏、转灰度后上传；字体上传；设备存储和 Wi-Fi。

**下载字体**（“字体”页第一行）：用已保存的 Wi-Fi 下载开源中文字体到 TF 卡 `fonts/`，带进度和取消；每款有几条线路（jsDelivr 优先，GitHub / unpkg 备用），失败自动换下一条；下载前检查 TF 卡剩余空间；下完点“使用”即设为阅读字体。字体不编进固件。

| 字体 | 文件 | 大小 | 许可证 | 来源 |
| --- | --- | --- | --- | --- |
| 霞鹜文楷 Lite v1.530 | LXGWWenKaiLite-Regular.ttf（TTF/glyf） | 13.3 MB | SIL OFL 1.1 | https://github.com/lxgw/LxgwWenKai-Lite |
| 朱雀仿宋 v0.212（预览版） | ZhuqueFangsong-Regular.ttf（TTF/glyf） | 8.4 MB | SIL OFL 1.1 | https://github.com/TrionesType/zhuque （npm 包 `@fontpkg/zhuque-fangsong-technical-preview`） |
| 寒蝉端黑 VF v1.300 | ChillDuanSansVF.ttf（可变 TTF，glyf+gvar，可调字重） | 15.6 MB | SIL OFL 1.1 | https://github.com/Warren2060/ChillDuanSans （npm 包 `@fontpkg/chill-duan-sans-vf`） |
| 得意黑 v2.0 | SmileySans-Oblique.ttf（TTF/glyf） | 2.5 MB | SIL OFL 1.1 | https://github.com/atelier-anchor/smiley-sans （npm 包 `@fontpkg/smiley-sans`） |

寒蝉端黑的静态版只有 OTF（CFF 轮廓），本机字体引擎读不了，所以用可变 TTF 版。

**同步与书源**（应用页）：KOReader 进度同步；两个 OPDS 书库和一个 WebDAV 网盘，浏览目录、下载 EPUB / TXT 到书架，断线后再点同一本书会从断点续传；OPDS 书库支持搜索（屏幕键盘输入英文书名或作者，用书库的 OpenSearch 模板）；把阅读统计和进度备份到 WebDAV。地址和账号在传书网页「设备」→「同步与书源」里填，选“预设”会自动填好地址格式。

| 预设 | 地址 | 账号怎么拿 |
| --- | --- | --- |
| 坚果云 | `https://dav.jianguoyun.com/dav/` | 用户名是坚果云登录邮箱；密码要用**应用密码**：网页版右上角账户名 → 账户信息 → 安全选项 → 第三方应用管理 → 添加应用密码（手机 App：设置 → 第三方应用管理）。免费版每 30 分钟最多 600 次请求，每个目录最多列出 750 项。 |
| Alist / OpenList | `http://NAS地址:5244/dav/` | 百度网盘、阿里云盘、115、夸克等先在 Alist / OpenList 后台挂载；用户名密码是 Alist 的账号，用户要勾选 WebDAV 读取权限。百度网盘等直链要特定 UA 的存储，把该存储的 WebDAV 策略设成“本地代理”。 |
| Nextcloud | `https://服务器/remote.php/dav/files/用户名/` | 先填用户名再选预设会自动补全；密码用 Nextcloud 设置 → 安全 → 设备与会话 里生成的应用密码。 |
| 群晖 NAS | `https://NAS地址:5006/共享文件夹/` | 套件中心装 WebDAV Server，启用 HTTPS（5006）；用 DSM 账号。 |
| Project Gutenberg（OPDS） | `https://www.gutenberg.org/ebooks/search.opds/`（古登堡官方说明的 OPDS 入口） | 公版书，免费，无需账号（选这个预设会清空账号密码）。 |
| Standard Ebooks（OPDS） | `https://standardebooks.org/feeds/opds` | 精校公版英文书；OPDS 目录只对 Patrons Circle 会员开放：用户名填会员邮箱，密码留空。 |
| calibre-web / calibre 内容服务器 | `http://地址:8083/opds` / `http://地址:8080/opds` | 自己电脑或 NAS 上的书库。 |

只接入公开合法的书库和自己的网盘，不提供任何盗版资源站。

**文件**（应用页）：浏览 TF 卡和内置存储，显示文件夹、文件和大小；点 EPUB / TXT 直接阅读，点 JPG / PNG 全屏预览（2 MB 以内）；长按确认后删除（文件夹只能删空的）；以点开头的隐藏文件不显示。

**手势与按键**
- 任意页面：从顶边往下滑打开快捷面板（整屏刷新、锁屏、书架、微信读书、传书、设置）；从底边往上滑回首页。
- KEY3 和底栏的圆形按钮都是回首页，不再有演示菜单。
- 从首页或书架打开的书，退出阅读后回到原来的页面。

**其他**
- 开机画面：AJie 字标和一句读书诗。
- 联网时自动对时（SNTP），写进主板时钟，休眠也继续走时。
- 内置字体补齐了 GB2312 一级 3755 个常用汉字；内置字体是固定字重，想要粗体请在 TF 卡放完整字体（`sdcard/fonts/`）并在“字体”里选用。

## 刷机

**以后升级用网页**：传书网页「设备」页里有「固件升级」，选 `dist/AJie-x.y.z-app.bin` 上传，设备会自动重启进新版本；新版本起不来会自动回滚到旧版本。

**资源镜像**：内置字体不再编进程序，单独放在 flash 的 `assets` 分区（0xD20000 起，0x290000 ≈ 2.56 MB），文件是 `dist/AJie-x.y.z-assets.bin`（源码构建产物 `build/ajie-assets.bin`，`idf.py build` 自动生成，字体变了自动重建）。同一个「固件升级」可以上传它：设备按文件头认出是资源镜像，校验后写进 `assets` 分区再重启。只有字体变了的版本才需要重新传它。

**从 0.7.x 升到这一版必须程序和资源都装上**，三选一：

1. 网页安装（五段，一次写好）；
2. USB 刷机（下面的命令或 `tools/flash_ajie.sh`）；
3. 网页「固件升级」先传 `AJie-x.y.z-app.bin`，设备重启后会显示 “Assets missing” 提示页（英文+拼音，并照常开传书网页：存过 Wi-Fi 就连上并显示网址，没存过就开热点 `ReadPico-xxxx` / 密码见设备屏幕 / `http://192.168.4.1`），在网页「设备 → 固件升级」再传 `AJie-x.y.z-assets.bin`，设备重启后恢复正常。分区表不用改：旧分区表没有 `assets` 这一项时，程序会按同一位置补登记。

资源分区以后坏了或被清空，开机也是这个提示页，按第 3 步补传资源镜像即可。

**USB 刷机**（第一次从 0.2.0 及更早版本升级必须用 USB，因为分区表变了）。分五段写，不要用合并镜像，也不要整片刷：合并镜像会把 0x9000–0x10000 填空，等于清掉 NVS（Wi-Fi、微信读书登录、设置、进度都会丢）；整片刷会抹掉内置书库。

```bash
python -m esptool --chip esp32s3 -p /dev/cu.usbmodem* -b 460800 write-flash 0x0 dist/AJie-x.y.z-bootloader.bin 0x8000 dist/AJie-x.y.z-partition-table.bin 0x10000 dist/AJie-x.y.z-app.bin 0xd10000 dist/AJie-x.y.z-otadata.bin 0xd20000 dist/AJie-x.y.z-assets.bin
```

源码目录里也可以直接运行 `tools/flash_ajie.sh [串口] [构建目录]`（会先用 `tools/mk_assets.py --check` 校验资源镜像）。NVS 设置、Wi-Fi、阅读进度、统计和内置书库分区（0x410000 起 5 MB）都不会被改动。

分区表（`partitions_16M.csv`）：nvs 0x9000、phy 0xE000、ota_0 0x10000（4 MB）、storage 0x410000（5 MB，内置书库）、ota_1 0x910000（4 MB）、otadata 0xD10000、assets 0xD20000（0x290000，资源镜像）、coredump 0xFB0000（64 KB，崩溃转储）、nvs_ext 0xFC0000（192 KB，预留的扩展 NVS），0xFF0000 之后 64 KB 空着。前六项和 0.7.x 一字不差；刷机和网页安装只写 assets，不写也不擦 coredump 和 nvs_ext。


## 开发

- 编译：ESP-IDF v6.1，`idf.py build`。
- 不刷机看界面：`tools/ajie_preview/run.sh`，把开机画面、各个首页样式、小组件页、统计、书架、设置、面板、微信读书各状态、屏保画成图，放在 `build/ajie-preview/`。
- 图标：`tools/gen_ajie_icons.py` 生成 `main/ui/ajie_icons.h`。
- 内置字体：`tools/gen_builtin_font.py`（需要 fonttools）。改了界面文字要重新生成；它输出 `main/assets/builtin.ttf`，构建时由 `tools/mk_assets.py` 打进资源镜像 `build/ajie-assets.bin`（`tools/run_ajie_assets_host_test.sh` 做主机校验）。
- 资源缺失提示页的 ASCII 点阵：`tools/gen_rescue_font.sh` 生成 `main/font/rescue_font.h`。
- 微信读书协议测试：`tools/run_weread_host_test.sh`。

## 发布在线更新（固件自动检查更新）

设备在“设置 → 系统 → 固件更新”或传书网页“设备 → 设置 → 固件更新”里填一个**更新清单地址**（默认留空 = 从不检查）。
填了之后，设备每次联网（每天最多一次）取一次清单；有更高版本时首页顶部出现“发现新固件 x.y.z · 点此查看”，
用户点进去看更新说明、再点两次“下载并安装”，设备自己下载、校验 sha256、写入另一 OTA 槽（需要时也写资源分区），然后重启。
新固件要“运行满 60 秒且有过一次操作”才会被确认；在那之前崩溃或看门狗重启，bootloader 自动回到旧固件。

发布一个版本的步骤（GitHub Releases、自己的网站或任何 HTTPS 静态文件都行）：

1. 编译：`idf.py build`，得到 `build/AJie.bin`（程序）和 `build/ajie-assets.bin`（资源镜像，内置字体等）。
   `CMakeLists.txt` 里的 `PROJECT_VER` 就是版本号，必须比用户手上的版本高（按“主.次.修订”三段数字比较）。
2. 改名上传两个文件，例如 `AJie-0.11.0.bin`、`AJie-0.11.0-assets.bin`。
3. 算 sha256 和大小：`shasum -a 256 AJie-0.11.0.bin`，`stat -f %z AJie-0.11.0.bin`（Linux 用 `sha256sum`、`stat -c %s`）。
4. 照 `tools/ajie-update-manifest.example.json` 写清单并上传到固定地址（比如 Release 里的 `ajie-update.json`，
   或网站上的 `https://…/ajie/update.json`），每次发版只改清单内容、地址不变：
   - `version`：新版本号，要与程序里的版本完全一致（设备会核对，不一致拒绝安装）。
   - `min_version`：能直接在线升到这一版的最低版本；更旧的设备只提示“请先用网页安装或 USB 刷机”。
   - `notes`：更新说明，设备上最多显示约 12 行，`\n` 换行。
   - `app.url / app.sha256 / app.size`：程序文件；地址可以是会跳转的下载链接（最多 5 次重定向）。
   - `assets`（可选）：资源镜像；`tag` 填资源镜像的标签（默认等于版本号）。设备上资源标签相同就跳过、不重写。
     有 TF 卡时资源镜像先下到卡上校验完再写分区；没卡时边下边写、在最后写头之前核对 sha256。
5. 设备端：电量低于 30% 时拒绝安装；当前固件还在 60 秒试用期时也拒绝（与网页升级规则相同）。

网页“设备 → 固件升级”手动上传固件或资源镜像时，要输入设备传书页标题右侧显示的 **4 位升级码**（每次打开传书重新生成，
错 5 次本次不再接受），防止同一局域网里的其他人刷机。
