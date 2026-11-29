#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# NVS 护栏与键迁移的主机测试。/ Host test of the NVS guard tiers and migration step count.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/host-tests
gcc -std=gnu11 -Wall -Wextra -Werror -Imain tools/ajie_nvs_guard_host_test.c -o build/host-tests/ajie_nvs_guard
./build/host-tests/ajie_nvs_guard
