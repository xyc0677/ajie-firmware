#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# 一键跑所有还能用的主机测试并汇总（macOS / Linux，需要 cc 与 python3；EPUB 压缩部分需要 zlib 头文件）。
# Run every working host test and summarize (macOS / Linux; needs cc and python3; the EPUB part needs zlib headers).
#
# 已停用（桩过期或只能在 GNU ld 上跑，恢复前要补桩）/ Retired (stale stubs or GNU-ld only; restore after updating the stubs):
#   run_app_loop_host_tests.sh      app_loop.c / ui_menu 的头文件与符号已大幅变化 / headers and symbols changed a lot
#   run_epub_host_tests.sh          用了 -Wl,--wrap=free，只有 GNU ld 支持 / uses -Wl,--wrap=free, GNU ld only
#   run_book_management_tests.sh    依赖旧版阅读器源码布局 / depends on the old reader source layout
#   tools/book_storage_host_test.c, tools/book_store_host_test.c   book_progress.c 用了 NVS 条目遍历，桩要补 / the NVS stub needs nvs_entry_*
set -uo pipefail
cd "$(dirname "$0")/.."
TESTS=(
  run_ajie_assets_host_test.sh
  run_ajie_games_host_test.sh
  run_ajie_info_host_test.sh
  run_ajie_library_host_test.sh
  run_ajie_nvs_guard_host_test.sh
  run_transfer_name_host_test.sh
  run_book_import_host_test.sh
  run_ajie_lunar_host_test.sh
  run_ajie_notes_md_host_test.sh
  run_ajie_cover_gen_host_test.sh
  run_ajie_overlay_host_test.sh
  run_ajie_stats_host_test.sh
  run_ajie_shelves_host_test.sh
  run_ajie_subs_host_test.sh
  run_ajie_update_host_test.sh
  run_ajie_i18n_host_test.sh
  run_ajie_ime_host_test.sh
  run_ajie_ui_fast_host_test.sh
  run_book_host_tests.sh
  run_book_formats_host_test.sh
  run_book_formats2_host_test.sh
  run_book_lex_host_test.sh
  run_book_open_cache_host_test.sh
  run_book_layout_widow_host_test.sh
  run_display_host_test.sh
  run_weread_host_test.sh
  run_wifi_qr_host_test.sh
)
LOGDIR=${LOGDIR:-build/host-test-logs}
mkdir -p "$LOGDIR"
pass=0; fail=0; failed=()
for t in "${TESTS[@]}"; do
  # 环境变量 SKIP_TESTS（空格分隔的脚本名）里的测试跳过，并在汇总里标出。/ Tests named in SKIP_TESTS (space separated) are skipped and listed.
  case " ${SKIP_TESTS:-} " in *" $t "*) printf 'SKIP  %s\n' "$t"; continue ;; esac
  if bash "tools/$t" >"$LOGDIR/$t.log" 2>&1; then
    printf 'PASS  %s\n' "$t"; pass=$((pass + 1))
  else
    printf 'FAIL  %s  (log: %s/%s.log)\n' "$t" "$LOGDIR" "$t"; fail=$((fail + 1)); failed+=("$t")
  fi
done
echo "----"
echo "通过 $pass，失败 $fail / passed $pass, failed $fail"
[ "$fail" -eq 0 ]
