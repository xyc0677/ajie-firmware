# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 资源分区：映射、校验、网页重写。/ AJie assets partition: map, verify, web rewrite.
idf_component_register(SRCS "ajie_assets_format.c" "ajie_assets.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_partition
    PRIV_REQUIRES spi_flash heap log esp_system nvs_flash)
