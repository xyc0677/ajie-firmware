# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: MIT
# 微信读书网页接口客户端；协议移植自 CrossMux（MIT，见 LICENSE-CrossMux-MIT.txt）。
# WeRead web API client; protocol ported from CrossMux (MIT, see LICENSE-CrossMux-MIT.txt).
# cJSON 由 read_pico_transfer 的清单引入（espressif/cjson），这里不另加清单以免改动 dependencies.lock。
# cJSON comes from read_pico_transfer's manifest (espressif/cjson); no extra manifest here, so dependencies.lock stays put.
idf_component_register(SRCS "weread.c" "weread_proto.c" "weread_epub.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES esp_http_client esp-tls mbedtls nvs_flash esp_timer esp_hw_support heap log espressif__cjson
                  esp_netif fatfs)
