# AJie 真机冒烟测试 / On-device smoke test

刷机后自动走一遍关键页面并断言日志，替代“全靠手动点”。/ After flashing, walk the key pages and assert on the log.

## 用法 / Usage

```bash
. ~/esp/esp-idf-v6.1/export.sh            # 要 pyserial / needs pyserial
python3 tools/smoke/smoke.py              # 自动找 /dev/cu.usbmodem*，复位、握手、巡检、报告
python3 tools/smoke/smoke.py --book /sdcard/books/xxx.epub --json smoke.json
python3 tools/smoke/smoke.py --offline some-serial.log   # 只分析一份已有日志（panic、E 级日志、翻页耗时）
python3 tools/smoke/smoke.py --selftest                  # 用模拟板子自测脚本本身，不需要硬件
```

前提：板子唤醒（深睡时电脑看不到串口）、插着 USB、TF 卡上有一本可读的书（脚本不会替你拷书；没有书会跳过阅读检查并报失败）。
退出码：0 通过，1 有断言失败，2 基础设施问题（没串口、没开机、握手失败）。

## 做什么 / What it does

1. 复位板子，等 `UI ready`，记开机耗时。
2. 在开机 60 秒内发 `!aj hello` 握手，启用设备端调试控制台。
3. 首页 → 设置 → 返回 → 书架，每步用 `!aj state` 确认当前页。
4. 打开书库里第一本可读的书（或 `--book`），用电源键翻 30 页（`!aj key pwr`），从日志里统计每次 `reader time turn … turn=` 的准备耗时（最大值、P95）和可见耗时。
5. 点中间区开关工具栏，开关夜间模式。
6. 断言：无 panic / abort / 看门狗；无 E 级日志（已知无害的列在脚本里）；内部堆余量和最大连续块；翻页准备耗时；开机耗时。阈值可用 `--turn-max-ms` 等参数改。

不做锁屏（板子会进深睡掉线）。

## 设备端命令口 / Device-side command port

固件里的 `main/ajie_debug_console.c`，说明和命令表见 `main/ajie_debug_console.h`。

- **只走 USB 线**：读 USB-Serial-JTAG（接电脑的那根线），不开任何网络接口，Wi-Fi 上收不到命令。
- **默认锁着**：开机后 60 秒内收到 `!aj hello` 才启用，之后有效到重启；日常使用时串口上没人发这行，控制台就一直是锁的。
- 命令必须以 `!aj ` 开头，回复行以 `AJ ` 开头；其他字节一律忽略。
- 注入走主循环已有路径：触摸（含三个触摸键）按帧送给手势识别，电源键点击送进 PMU 事件层。电源键注入只在阅读正文页接受（别处的短按是锁屏）。
- 可用 `AJIE_DEBUG_CONSOLE=0` 编译掉整个功能。

命令：`hello` `bye` `key 1|2|3|pwr|pwr2` `tap x y` `swipe x0 y0 x1 y1` `open <标题片段>` `goto home|shelf|settings|book <路径>` `night 0|1` `books` `shot` `state` `log-mark <文字>`。
