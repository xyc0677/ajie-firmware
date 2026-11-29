# Contributing

AJie is a small personal project. Issues and pull requests are welcome.

- Build and flash instructions are in [README.md](README.md); host-side tests run with `tools/run_host_tests.sh`.
- CI (`.github/workflows/ci.yml`) builds the firmware in the `espressif/idf:v6.1` container on every push and pull request and
  runs the host tests; the firmware build must pass. The host-test step is advisory until every test is verified on Linux.
- Keep new files under Apache-2.0 with an SPDX header (`SPDX-FileCopyrightText: <year> <name>`).
- If you add or change third-party code or data, update [THIRD_PARTY.md](THIRD_PARTY.md) and keep the original
  license text next to it.
- Comments are bilingual (Chinese first, English second) in the existing style; keep that.
- Please do not flash merged whole-flash images (see the warning in the README).

贡献说明：欢迎提 issue 和 PR。构建与刷机见 README；持续集成会在每次提交和 PR 上用 ESP-IDF 容器完整编译固件（必须通过）并跑主机测试（暂作参考）；新文件请加 SPDX 头并使用 Apache-2.0；新增或修改第三方代码、数据时请同步更新
THIRD_PARTY.md 并保留原许可证；注释沿用中文在前、英文在后的双语风格；不要刷合并的整片镜像。
