set(main_requires
    read_pico
    read_pico_transfer
    read_pico_search
    espressif__qrcode
    continuous_du
    e0470_epaper_waveform
    read_pico_pmu
    fatfs
    wear_levelling
    bootloader_support
    spi_flash
    heap
    nvs_flash
    esp_hw_support
    esp_rom
    esp_driver_gpio
    esp_driver_usb_serial_jtag
    esp_app_format
    lwip
    esp_netif
    esp_timer
    weread
    esp_http_client
    esp-tls
    app_update
    espressif__cjson
    ajie_assets
    # AJie：崩溃转储写到 coredump 分区（MINIMAL_BUILD 下要显式拉进来）。/ AJie: crash dumps to the coredump partition (must be pulled in under MINIMAL_BUILD).
    espcoredump
    # AJie：密码哈希用 PSA Crypto（mbedTLS）。/ AJie: passcode hashing via PSA Crypto (mbedTLS).
    mbedtls
    # AJie USB 传书：TinyUSB MSC、自管 SDMMC、USB PHY 切回 USB-Serial-JTAG。
    # AJie USB transfer: TinyUSB MSC, our own SDMMC, routing the USB PHY back to USB-Serial-JTAG.
    espressif__esp_tinyusb
    sdmmc
    esp_driver_sdmmc
    esp_hal_usb
)
idf_component_register(
    SRCS
        "app_main.c"
        "ajie_assets_rescue.c"
        "display.c"
        "ajie_perf.c"
        "sleep.c"
        "settings.c"
        "ajie_time.c"
        "ajie_prefs.c"
        "ajie_nvs_schema.c"
        "ajie_i18n.c"
        "ajie_user.c"
        "ajie_secure.c"
        "ajie_guard.c"
        "ajie_theme.c"
        "apps/app_ajie_lock.c"
        "apps/app_ajie_users.c"
        "apps/app_ajie_textinput.c"
        "ajie_ime.c"
        "ajie_stats.c"
        "ajie_year.c"
        "ajie_net.c"
        "ajie_weather.c"
        "ajie_session.c"
        "ajie_reliability.c"
        "ajie_nvs_rescue.c"
        "ajie_update.c"
        "ajie_update_src.c"
        "apps/app_ajie_diag.c"
        "ajie_webhooks.c"
        "ajie_lunar.c"
        "ajie_countdown.c"
        "ajie_words.c"
        "apps/app_ajie_words.c"
        "apps/ajie_study.c"
        "apps/app_ajie_poems.c"
        "apps/app_ajie_hanzi.c"
        "apps/app_ajie_flashcards.c"
        "apps/app_ajie_formula.c"
        "ui/ajie_widgets_extra.c"
        "apps/app_ajie_apps.c"
        "apps/app_ajie_calendar.c"
        "apps/app_ajie_countdown.c"
        "apps/app_ajie_timer.c"
        "apps/app_ajie_todo.c"
        "apps/app_ajie_memo.c"
        "apps/app_ajie_remind.c"
        "ajie_focus.c"
        "ajie_alarm.c"
        "ajie_todo.c"
        "apps/app_ajie_sudoku.c"
        "apps/app_ajie_2048.c"
        "apps/app_ajie_gomoku.c"
        "apps/app_ajie_transfer.c"
        "ajie_achievements.c"
        "apps/app_ajie_stats_ui.c"
        "apps/app_ajie_stats_book.c"
        "apps/app_ajie_year.c"
        "apps/app_ajie_stats_more.c"
        "apps/app_ajie_heatmap.c"
        "apps/app_ajie_day.c"
        "apps/app_ajie_profile.c"
        "apps/app_ajie_achievements.c"
        "apps/app_ajie_standby.c"
        "ui/ajie_sloppy.c"
        "ui/ajie_almanac_face.c"
        "apps/app_ajie_minesweeper.c"
        "apps/app_ajie_sokoban.c"
        "apps/app_ajie_klotski.c"
        "apps/app_ajie_24.c"
        "apps/app_ajie_tetris.c"
        "apps/app_ajie_idioms.c"
        "apps/app_ajie_woodfish.c"
        "apps/app_ajie_calculator.c"
        "apps/ajie_reader_extras.c"
        "book/ajie_bookmarks.c"
        "book/ajie_highlights.c"
        "book/book_lex.c"
        "book/book_open_cache.c"
        "ajie_book_import.c"
        "ajie_heapdiag.c"
        "book/ajie_book_search.c"
        "apps/ajie_reader_marks.c"
        "apps/ajie_reader_comic.c"
        "apps/ajie_reader_more.c"
        "apps/ajie_reader_curl.c"
        "book/ajie_gloss.c"
        "book/ajie_zhconv.c"
        "book/book_comic.c"
        "ajie_screensaver.c"
        "ajie_overlay.c"
        "ajie_touch_catch.c"
        "ajie_debug_console.c"
        "app/app_loop.c"
        "app/app_registry.c"
        "ui/ui_kit.c"
        "ui/ui_gesture.c"
        "ui/ui_wifi_qr.c"
        "ui/datamatrix.c"
        "ui/ui_menu.c"
        "ui/ajie_ui.c"
        "ui/ajie_splash.c"
        "apps/ajie_common.c"
        "apps/app_ajie_home.c"
        "apps/app_ajie_panel.c"
        "apps/app_ajie_shelf.c"
        "apps/app_ajie_settings.c"
        "apps/app_ajie_weread.c"
        "apps/app_ajie_sync.c"
        "apps/app_ajie_ha.c"
        "apps/app_ajie_backup.c"
        "ajie_ha.c"
        "ajie_backup.c"
        "book/ajie_shelves.c"
        "ajie_httpx.c"
        "ajie_sync_cfg.c"
        "ajie_kosync.c"
        "ajie_feeds.c"
        "ajie_extract.c"
        "ajie_epubw.c"
        "ajie_subs.c"
        "ajie_wrnotes.c"
        "ajie_wrnotes_fmt.c"
        "apps/app_ajie_subs.c"
        "apps/app_ajie_fonts.c"
        "apps/app_ajie_fontstore.c"
        "apps/app_ajie_netdiag.c"
        # AJie 系统功能：通知、截屏、面板磁贴、电源菜单、常亮、夜间同步、USB 传书、Calibre。
        # AJie system extras: notifications, screenshots, panel tiles, power menu, keep-awake, night sync, USB, Calibre.
        "ajie_sysx.c"
        "ajie_usbmsc.c"
        "ajie_calibre.c"
        "apps/app_ajie_sysx.c"
        "apps/app_ajie_files.c"
        "apps/app_ajie_about.c"
        "apps/app_ajie_perf.c"
        "apps/app_ajie_stats.c"
        "apps/app_ajie_widgets.c"
        "apps/app_ajie_weather.c"
        "ajie_ics.c"
        "ajie_agenda.c"
        "ajie_market.c"
        "ajie_jpath.c"
        "ajie_info_cfg.c"
        "ajie_info_net.c"
        "ajie_info_data.c"
        "ajie_info_fetch.c"
        "ajie_trmnl.c"
        "ajie_trmnl_img.c"
        "ui/ajie_info_ui.c"
        "apps/app_ajie_agenda.c"
        "apps/app_ajie_market.c"
        "apps/app_ajie_status.c"
        "apps/app_ajie_trmnl.c"
        "apps/app_ajie_album.c"
        "apps/app_ajie_frame.c"
        "apps/app_ajie_habits.c"
        "apps/app_ajie_stopwatch.c"
        "apps/app_ajie_counter.c"
        "apps/app_ajie_graycal.c"
        "apps/app_ajie_onboard.c"
        "apps/app_ajie_ledger.c"
        "apps/app_ajie_convert.c"
        "apps/app_ajie_score.c"
        # AJie 新应用：画板、象棋、纸牌接龙、数织、摇骰子、节拍器。/ AJie new apps: sketch, xiangqi, solitaire, nonogram, dice, metronome.
        "apps/app_ajie_sketch.c"
        "apps/app_ajie_xiangqi.c"
        "apps/app_ajie_solitaire.c"
        "apps/app_ajie_nonogram.c"
        "apps/app_ajie_dice.c"
        "apps/app_ajie_metronome.c"
        "apps/ajie_life.c"
        "ajie_habits.c"
        "ajie_ledger.c"
        "ui/ajie_widgets.c"
        "book/ajie_library.c"
        "book/ajie_cover_gen.c"
        "book/ajie_notes_md.c"
        "book/ajie_notes_export.c"
        "apps/app_home.c"
        "apps/app_book.c"
        "apps/app_book_img.c"
        "apps/app_transfer.c"
        "book/book_store.c"
        "book/book_progress.c"
        "book/book_source.c"
        "book/book_txt.c"
        "book/book_enc.c"
        "book/book_formats.c"
        "book/book_fmt.c"
        "book/book_fmt_common.c"
        "book/book_fmt_doc.c"
        "book/book_fmt_fb2.c"
        "book/book_fmt_mobi.c"
        "book/book_fmt_pdf.c"
        "book/book_epub.c"
        "book/book_image.c"
        "book/vendor/tjpgd.c"
        "book/zip_reader.c"
        "book/html_text.c"
        "book/book_layout.c"
        "book/gbk.c"
        "apps/app_sd.c"
        "apps/app_font_pick.c"
        "apps/app_selftest.c"
        "font/ttf_font.c"
        "factory/pmu_selftest.c"
        "factory/vcom_setup.c"
    REQUIRES ${main_requires}
    INCLUDE_DIRS "." "app" "apps" "font" "ui" "factory" "book"
    # AJie：内置字体不再编进程序，改放 assets 分区（见下方资源镜像）。
    # AJie: the built-in font is no longer compiled in; it lives in the assets partition (assets image below).
    EMBED_FILES
        "assets/lock_4bpp.bin"
        "assets/poems.txt"
)

# AJie 资源镜像：构建时用 tools/mk_assets.py 把 assets/builtin.ttf 打成 build/ajie-assets.bin（字体或脚本变了自动重建），
# 并登记进 idf.py flash / flash_args，写到 assets 分区。/ AJie assets image: at build time tools/mk_assets.py packs
# assets/builtin.ttf into build/ajie-assets.bin (rebuilt when the font or the script changes) and registers it with
# idf.py flash / flash_args at the assets partition.
idf_build_get_property(ajie_build_dir BUILD_DIR)
idf_build_get_property(ajie_python PYTHON)
idf_build_get_property(ajie_project_ver PROJECT_VER)
set(AJIE_ASSETS_BIN "${ajie_build_dir}/ajie-assets.bin")
set(AJIE_ASSETS_TOOL "${CMAKE_CURRENT_SOURCE_DIR}/../tools/mk_assets.py")
add_custom_command(OUTPUT "${AJIE_ASSETS_BIN}"
    COMMAND "${ajie_python}" "${AJIE_ASSETS_TOOL}" -o "${AJIE_ASSETS_BIN}" --tag "${ajie_project_ver}"
        "builtin.ttf=${CMAKE_CURRENT_SOURCE_DIR}/assets/builtin.ttf"
    DEPENDS "${AJIE_ASSETS_TOOL}" "${CMAKE_CURRENT_SOURCE_DIR}/assets/builtin.ttf"
    COMMENT "Packing AJie assets image"
    VERBATIM)
add_custom_target(ajie_assets_image ALL DEPENDS "${AJIE_ASSETS_BIN}")
if(CONFIG_PARTITION_TABLE_CUSTOM)
    partition_table_get_partition_info(ajie_assets_offset "--partition-name assets" "offset")
    if(ajie_assets_offset)
        esptool_py_flash_target_image(flash assets "${ajie_assets_offset}" "${AJIE_ASSETS_BIN}")
    endif()
endif()

# AJie：全局按体积优化（-Os）腾出程序空间，热路径保持 -O2：字形光栅化、排版、HTML 解析、图片解码、解压、
# 灰度贴图与页面绘制。/ AJie: the build optimizes for size (-Os) globally to free app space; hot paths stay at
# -O2: glyph rasterizing, layout, HTML parsing, image decoding, inflate, gray blits and page drawing.
set(AJIE_HOT_SOURCES
    "font/ttf_font.c"
    "book/book_layout.c"
    "book/html_text.c"
    "book/book_image.c"
    "book/zip_reader.c"
    "ui/ajie_ui.c"
    "display.c"
)
file(GLOB AJIE_HOT_VENDOR RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "book/vendor/*.c")
set_source_files_properties(${AJIE_HOT_SOURCES} ${AJIE_HOT_VENDOR} DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    PROPERTIES COMPILE_OPTIONS "-O2")
# -Os 下 GCC 的截断分析更保守，snprintf 本身会安全截断，这一项只作警告。
# Under -Os GCC's truncation analysis is more conservative; snprintf truncates safely, so keep this one a warning.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=format-truncation)
