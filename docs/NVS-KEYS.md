# AJie NVS 键清单与版本迁移 / NVS keys and schema migration

本文列出固件写进 NVS 的键、所属命名空间、默认值和版本，并说明“默认值改了、键换了名”时怎么升级而不丢用户的设置。
This lists the keys the firmware writes to NVS, their namespaces, defaults and versions, and how a changed default or a renamed key is upgraded without losing user settings.

## 1. 规则 / Rules

- 主 NVS（`nvs` 分区，约 500 个条目）放整机设置和少量小数据；多用户、逐书排版、阅读计划放扩展 NVS（`nvs_ext`）。默认用户（0）沿用旧命名空间，其他用户的同名命名空间在 `nvs_ext` 里，前缀 `u<id>_`（`ajie_user_nvs_open`）。
  The main NVS (about 500 entries) holds device settings and small data; multi-user data, per-book typesetting and reading plans live in `nvs_ext`. User 0 keeps the old namespaces, other users get the same names with a `u<id>_` prefix in `nvs_ext` (`ajie_user_nvs_open`).
- 键名最多 15 个字符。/ Key names are at most 15 characters.
- 写设置前先过余量护栏（`ajie_rel_nvs_guard`，限频 5 秒）：主 NVS 空闲低于 15% 就淘汰旧书进度（先归档到 TF 卡），低于 5% 强制淘汰；写入遇到“存储满”时清理一次并重试，设置不会因为存储满而悄悄丢掉。设置 → 高级设置 → 存储里能看到“主 x% · 扩展 y%”（已用）并一键清理。
  Before a setting is written it passes the headroom guard (`ajie_rel_nvs_guard`, rate-limited to 5 s): below 15% free the oldest reading progress is evicted (archived to the TF card first), below 5% it is forced; a write that hits "storage full" cleans once and retries, so a setting is never silently lost. Settings > Advanced > Storage shows "main x% · extension y%" (used) and a one-tap clean.

## 2. 版本迁移 / Schema migration

- 每个设置命名空间有一个 `schema` 键（u8）：记录这批键按第几版规则写的，没有该键 = 1（老设备）。框架在 `main/ajie_nvs_schema.c`（`ajie_nvs_schema_run`）。
  Every settings namespace has a `schema` key (u8) recording which rule set wrote its keys; a missing key means 1 (an old device). The framework is `main/ajie_nvs_schema.c` (`ajie_nvs_schema_run`).
- 改默认值或键的步骤 / To change a default or a key:
  1. 把该命名空间的版本常量加 1（`AJ_PREFS_SCHEMA`、`AJ_READ_SCHEMA`）。Bump that namespace's version constant.
  2. 在迁移函数（`migrate_user`、`migrate_read`）里写这一步：`existing` 为 true 表示老设备——用户没明确设置过的键，把**老缺省**写下来固定，用户改过的键不动；false 表示全新设备，直接用新缺省。Write the step in the migration function: `existing` true means an old device, so keys the user never set are written with the **old default** to freeze them and keys the user changed are untouched; false is a fresh device and simply uses the new default.
  3. 代码里的缺省改成新值。Change the default in code to the new value.
  4. 不再用“换个键名让默认生效”的办法（会把用户明确改过的值也丢掉）。Do not rename the key to make a default take effect (it also throws away values the user set).
- 已有迁移 / Existing steps:
  - `ajie` / 用户命名空间 schema 1 → 2：首页默认改成只有“在读”卡（`home` 缺省 `最近阅读` = 不加小组件，`homecards` 缺省 0）。老设备上没设置过这两项的，写入老缺省（`home` = 阅读概览，`homecards` = 概览/月历/诗词/天气/倒数日），外观不变。 Home default became the reading card only; old devices that never set the two keys keep the old defaults.
  - `ajread`：schema 1 为 0.12.x 的键集，暂无迁移。Schema 1 is the 0.12.x key set; no steps yet.
- 历史上的“换键”（保留作参考，旧键已不再读）/ Past key renames (kept for reference, old keys are no longer read)：`refresh` → `refresh2` → `refresh3`，`oanim` → `oanim2`，`rf` → `rf2` … `rf6`，`an` … → `an9`，`fl` → `fl2` … `fl5`，`cf` → `cf2`。

## 3. 命名空间 `ajie`（`ajie_prefs.c`、`ajie_theme.c`、传书页）/ namespace `ajie`

整机设置（所有用户共用）/ Device-wide:

| 键 key | 类型 | 缺省 default | 说明 / meaning |
|---|---|---|---|
| `sleep` | u8 | 5 | 自动休眠分钟（2/5/10/30/0 从不）/ auto-sleep minutes |
| `wr_ok` | u8 | 0 | 微信读书登录过 / WeRead logged in once |
| `style` | u8 | 0 | 界面风格（只有方块）/ UI style |
| `refresh3` | u8 | 1 | 系统刷新方式 0 清晰 1 柔和 2 流畅 / system refresh profile |
| `txt_clr` | u8 | 2 | 文字清晰度 0 柔和 1 标准 2 锐利 3 纯黑白 / text clarity |
| `oanim2` | u8 | 0 | 开书动画 / open animation |
| `kturn` | u8 | 1 | 阅读时按键翻页 / keys turn pages |
| `pwrturn` | u8 | 1 | 电源键翻页 / power key turns pages |
| `imezh` | u8 | 0 | 屏幕键盘上次用拼音（中文）模式 / on-screen keyboard was last in pinyin (Chinese) mode |
| `atime` | u8 | 1 | 联网自动对时 / auto time sync |
| `tz` / `tzauto` | u8 / u8 | 480 分钟（+48 偏移、按刻钟存）/ 1 | 时区、跟随天气城市 / time zone, follow the weather city |
| `frmode` `frstyle` `fridx` | u8 u8 u16 | 0 0 0 | 图片锁屏：换图方式、样式、下标 / picture lock |
| `ovbg` `ovpos` `ovpick` `ovidx` | u8 u8 u8 u16 | 0 0 0 0 | 透明图片屏保 / transparent-picture saver |
| `smartrf` | u8 | 1 | 智能刷新 / smart present |
| `settle` | u8 | 0 | 静置整理 / idle settle |
| `tcatch` | u8 | 0 | 刷屏时补发点按（实验）/ replay taps (experimental) |
| `imgdth` `imggam` `imglvl` | u8 | 0 1 1 | 图片抖动、灰阶曲线、自动色阶 / image dither, gray curve, auto levels |
| `deghost` | u8 | 0 | 去残影 / deghost |
| `night` | u8 | 0 | 夜间模式（全局反色）/ night mode |
| `lean` | u8 | 0 | 精简模式 / lean mode |
| `shelfdir` | blob | 空 empty | 指定的书架目录 / custom shelf folder |
| `devname` | blob | `AJie` | 设备名称（≤16 个字符，UTF-8 按字符计）：设置名字卡、开机画面、关于页、屏保署名等品牌位置；留空恢复默认 / device name (at most 16 characters, UTF-8 counted by character) shown in the brand spots; empty restores the default |
| `shview` | u8 | 0 | 书架视图 / shelf view |
| `tmode` | u8 | 见源码 see source | 传书页模式 / transfer page mode |
| `tbootp` | blob | 空 empty | 开机诗句（自定义）/ custom boot poem |
| `schema` | u8 | 2 | 键版本 / key version |

按用户保存（`user_key()`，每个用户一份）/ Per user:

| 键 key | 类型 | 缺省 default | 说明 / meaning |
|---|---|---|---|
| `saver` | u8 | 0 书籍封面 | 屏保 / screensaver |
| `sort` | u8 | 0 最近阅读 | 书架排序 / shelf sort |
| `clock` | u8 | 0 | 时钟样式 / clock style |
| `home` | u8 | **最近阅读（= 不加小组件）**；老设备固定为 阅读概览 | 首页组件 / home widget |
| `homecards` | u32 | **0**；老设备固定为 概览+月历+诗词+天气+倒数日 | 首页卡片组位图 / home card deck bitmap |
| `ticon` `tdeco` `tclk` `tpoem` | u8 | 0 1 0 0 | 主题：图标、装饰密度、首页时钟、开机诗句 / theme |
| `tpack` | blob | 空 empty | 屏保图片包 / saver picture pack |

## 4. 命名空间 `ajread`（`ajie_reader_extras.c`，按用户）/ namespace `ajread` (per user)

逐书排版把同类值按书路径哈希另存在 `ajbook`（`nvs_ext`），打开书时覆盖这里的全局值。
Per-book typesetting stores the same kind of values under `ajbook` (`nvs_ext`, by path hash) and overlays these globals when a book opens.

| 键 key | 缺省 default | 说明 / meaning |
|---|---|---|
| `rf6` | 清晰（纯黑白）/ crisp | 阅读刷新方式（清晰/柔和两档）/ reader refresh mode |
| `fl5` | 8 页 / 8 pages | 整屏刷新间隔档（1/4/8/12/从不）/ full-refresh interval |
| `cf2` | 关 off | 换章整屏刷新 / chapter flash |
| `an9` | 0 关 off | 翻页动画档（11 档）/ page-turn animation |
| `ls2` `mg2` `ps2` | 3 3 2 | 行距、左右边距、段距档 / line pitch, side margin, paragraph gap steps |
| `iem` | 2 | 首行缩进字数 0..3 / first-line indent in ems（旧键 `in` 仍兼容读取 / legacy `in` is still read）|
| `gl` | 0 关 off | 辅助线 / reading guide lines |
| `mtb` `trk` `wgt` | 0 1 0 | 上下边距、字距、字重档 / top-bottom margin, tracking, weight |
| `jst` `ksk` `hng` `asp` `afm` | 0 1 0 0 1 | 两端对齐、避头尾、悬挂标点、中西文间距、TXT 自动排版 / justify, kinsoku, hanging punctuation, auto space, TXT auto layout |
| `wdw` | 1 | 孤行寡行控制 / widow-orphan control |
| `rmn` `swp` | 1 0 | 页脚剩余提示档、仅滑动翻页 / footer remaining hint, swipe-only turning |
| `bg` | 0 | 阅读背景 / reading background |
| `st` `st2` | 见源码 see source | 页脚/页眉显示项 / status items |
| `tz` | blob，默认九宫格 / default nine-zone map | 点击分区 / tap zones |
| `ls` `mg` `ps` `in` | 旧版 3 档键，仍兼容读取 / legacy 3-step keys, still read | 被 `ls2` `mg2` `ps2` `iem` 覆盖 / overridden by the new keys |
| `schema` | 1 | 键版本 / key version |

## 5. 其他命名空间 / Other namespaces

下列由代码自动汇总（命名空间、键、类型、所在文件），缺省值见各文件。
Collected from the code (namespace, key, type, file); see each file for defaults.

### `aj2048`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `best` | blob | `app_ajie_2048.c` |

### `ajapps`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `pins` | blob | `app_ajie_apps.c` |
| `use` | blob | `app_ajie_apps.c` |

### `ajbk`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `sec` | u8 | `ajie_backup.c` |

### `ajha`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `token` | str | `ajie_ha.c` |

### `ajie_fx`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `fxcfg` | blob | `ajie_alarm.c` |
| `remind` | blob | `ajie_alarm.c` |
| `rlast` | blob | `ajie_alarm.c` |

### `ajmetro`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `bpm` | u8 | `app_ajie_metronome.c` |
| `meter` | u8 | `app_ajie_metronome.c` |

### `ajnono`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `game` | blob | `app_ajie_nonogram.c` |

### `ajread2`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `cc` | u8 | `ajie_reader_more.c` |
| `cr` | u8 | `ajie_reader_more.c` |
| `gs` | u8 | `ajie_reader_more.c` |
| `rt` | u8 | `ajie_reader_more.c` |
| `vt` | u8 | `ajie_reader_more.c` |
| `zh` | u8 | `ajie_reader_more.c` |

### `ajrel`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `crash_f` | str | `ajie_reliability.c` |
| `crash_n` | u8 | `ajie_reliability.c` |
| `crash_s` | str | `ajie_reliability.c` |
| `crash_t` | u32 | `ajie_reliability.c` |
| `lowbat` | u8 | `ajie_reliability.c` |
| `bat_sb` | u32 | `ajie_reliability.c`（待机放电斜率，permille/小时 ×10，用于“估算还能用” / standby discharge slope） |
| `bat_rd` | u32 | `ajie_reliability.c`（读书放电斜率 / reading discharge slope） |

### `ajsec`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `fails` | u8 | `ajie_secure.c` |

### `ajsol`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `game` | blob | `app_ajie_solitaire.c` |

### `ajstat`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `b` | blob | `ajie_stats.c` |
| `x` | blob | `ajie_stats.c` |

### `ajsubs`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `day` | u32 | `ajie_subs.c` |

### `ajsudoku`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `game` | blob | `app_ajie_sudoku.c` |

### `ajsync`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `ks_pend` | blob | `ajie_kosync.c` |

### `ajsysx`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `p` | blob | `ajie_sysx.c` |

### `ajupd`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `avail` | str | `ajie_update.c` |
| `day` | u32 | `ajie_update.c` |
| `done` | str | `ajie_update.c` |
| `skip` | str | `ajie_update.c` |
| `url` | str | `ajie_update.c` |

### `ajusers`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `cur` | u8 | `ajie_user.c` |
| `t` | blob | `ajie_user.c` |

### `ajwords`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `cfg` | blob | `ajie_words.c` |

### `ajwx`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `city` | str | `ajie_weather.c` |
| `hc` | u8 | `ajie_weather.c` |
| `lat` | i32 | `ajie_weather.c` |
| `lon` | i32 | `ajie_weather.c` |
| `wx` | blob | `ajie_weather.c` |

### `ajxq`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `game` | blob | `app_ajie_xiangqi.c` |

### `rp_books`

| 键 key | 类型 type | 文件 file |
|---|---|---|
| `last` | str | `book_progress.c` |
| `seq` | u32 | `book_progress.c` |

## 6. 维护 / Maintenance

- 新增键：键名 ≤ 15 字符，先查本表避免重名；用户设置类用 `ajie_user_nvs_open`（按用户），整机类用 `nvs_open`。
  New key: ≤ 15 characters, check this table for clashes; user settings use `ajie_user_nvs_open` (per user), device-wide ones `nvs_open`.
- 改本表时一并改迁移函数和 `AJ_*_SCHEMA`。/ When this table changes, change the migration function and `AJ_*_SCHEMA` with it.
