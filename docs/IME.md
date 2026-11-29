# 屏幕拼音输入法 / On-screen pinyin input

设备上所有“输入文字”的页面都走共用的输入页（`main/apps/app_ajie_textinput.c`）：下方是 10×4 字母键，右下“英文/拼音”键切换模式，上方候选条点字上屏；
空格选第一个候选，数字 1–6 选当前页的候选，退格先删拼音再删文字，“完成”保存。上次的中/英状态记在 NVS（`imezh`）。
Every text-entry page on the device uses the shared input page: a 10x4 letter grid, an English/Pinyin key at the bottom right, and a candidate bar above; space
picks the first candidate, digits 1-6 pick one on the current page, backspace removes pinyin first and then text, Done saves. The last mode is remembered.

- 引擎：`main/ajie_ime.c`（不分配堆内存；音节前缀 → 同音字，再补全）。字表：`main/ajie_ime_table.inc`（GB2312 一二级共 9185 项，约 22 KB 只读），
  由 `tools/gen_ime_table.py` 生成（读音来自 `components/read_pico_search` 的 pypinyin 数据）。
- 已接入：设置 → 设备名称、用户改名与新建用户、待办新增、书架搜索与新建分类。
- 还没接入（各有自己的键盘/页面状态）：阅读笔记与划线批注（阅读器内的输入层）、同步页 OPDS 搜索、Wi-Fi 密码页、便签。
- 主机测试：`tools/run_ajie_ime_host_test.sh`；预览：`tools/ajie_ime_preview/run.sh`（截图在 `docs/ime-preview/`）。
