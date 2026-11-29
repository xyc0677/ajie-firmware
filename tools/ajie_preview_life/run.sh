#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
# AJie 生活工具主机预览：相框、习惯、秒表、计数器、记账、换算、乐谱。TF 卡换成 $OUT/sd（示例照片和曲谱由 Pillow 生成），
# 输出各页 PGM（有 Pillow 时再转 PNG），并列出内置字体缺的字。
# AJie life-tools host preview. The TF card is $OUT/sd (sample photos and scores drawn with Pillow); writes PGM
# (and PNG with Pillow) per page and lists characters missing from the built-in font.
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-build/ajie-preview-life}
PY=${PYTHON:-python3}
rm -rf "$OUT/sd"
mkdir -p "$OUT/sd/photos" "$OUT/sd/pictures" "$OUT/sd/scores/月光奏鸣曲" "$OUT/sd/.ajie"
$PY - "$OUT/sd" <<'PYEOF'
import sys, json, datetime, random
root = sys.argv[1]
day = (datetime.date(2026, 11, 28) - datetime.date(1970, 1, 1)).days
random.seed(7)
def log(goal, p):
    return [0] + [goal if random.random() < p else random.randint(0, goal - 1) if goal > 1 else 0 for _ in range(80)]
items = [{"name": "喝水", "goal": 8, "log": log(8, .6)}, {"name": "阅读", "goal": 1, "log": log(1, .8)},
         {"name": "运动", "goal": 1, "log": log(1, .5)}, {"name": "早睡", "goal": 1, "log": log(1, .4)},
         {"name": "冥想", "goal": 1, "log": log(1, .7)}]
json.dump({"day": day, "items": items}, open(root + "/.ajie/habits.json", "w"), ensure_ascii=False)
try:
    from PIL import Image, ImageDraw
except ImportError:
    sys.exit(0)
for i in range(3):
    im = Image.new("L", (900, 1200) if i != 1 else (1400, 900), 230)
    d = ImageDraw.Draw(im)
    for k in range(0, 1400, 6): d.line([(k, 0), (k - 600, 1200)], fill=60 + (k * 7 + i * 50) % 150, width=3)
    d.ellipse([200, 250, 700, 750], fill=40 + i * 60)
    d.rectangle([100, 850, 800, 1000], fill=200 - i * 40)
    im.save(f"{root}/photos/photo{i + 1}.jpg", quality=88)
for n, page in enumerate(["p1.jpg", "p2.png", "p10.jpg"]):
    im = Image.new("L", (1240, 1754), 255)
    d = ImageDraw.Draw(im)
    d.text((520, 60), f"Sonata  page {n + 1}", fill=0)
    for s in range(9):
        y0 = 180 + s * 170
        for l in range(5): d.line([(80, y0 + l * 18), (1160, y0 + l * 18)], fill=0, width=2)
        for x in range(140, 1150, 70):
            y = y0 + (x * 7 + s * 13) % 72
            d.ellipse([x, y, x + 20, y + 15], fill=0)
            d.line([(x + 19, y + 7), (x + 19, y - 45)], fill=0, width=2)
        for x in (80, 420, 780, 1160): d.line([(x, y0), (x, y0 + 72)], fill=0, width=3)
    if page.endswith(".png"): im = im.resize((700, 990))  # PNG 解码上限约 100 万像素 / PNG decode cap is about 1M pixels
    im.save(f"{root}/scores/月光奏鸣曲/{page}", **({"quality": 85} if page.endswith(".jpg") else {}))
open(root + "/scores/练习曲集.cbz", "wb").write(b"PK")
PYEOF
cc -std=gnu11 -O1 -g -w -c managed_components/espressif__cjson/cJSON/cJSON.c -o "$OUT/cJSON.o"
cc -std=gnu11 -O1 -g -w -Itools/book_image_stubs -Itools/ajie_preview_apps/stubs -Imain/book -c main/book/book_image.c -o "$OUT/book_image.o"
cc -std=gnu11 -O1 -g -w -Imain/book -c main/book/vendor/tjpgd.c -o "$OUT/tjpgd.o"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unused-function -O1 -g \
    -fsanitize=address,undefined -DAJ_SD_ROOT="\"$OUT/sd\"" -DAJ_LIFE_DIR="\"$OUT/sd/.ajie\"" \
    -Itools/ajie_preview_life/stubs -Imain -Imain/ui -Imain/app -Imain/font -Imain/apps -Imain/book \
    -Imanaged_components/espressif__cjson/cJSON \
    tools/ajie_preview_life/preview.c tools/ajie_preview_apps/poems_blob.c main/ui/ajie_ui.c main/ajie_prefs.c \
    main/ajie_lunar.c main/apps/ajie_life.c main/ajie_habits.c main/ajie_ledger.c \
    main/apps/app_ajie_frame.c main/apps/app_ajie_habits.c main/apps/app_ajie_stopwatch.c main/apps/app_ajie_counter.c \
    main/apps/app_ajie_ledger.c main/apps/app_ajie_convert.c main/apps/app_ajie_score.c \
    "$OUT/cJSON.o" "$OUT/book_image.o" "$OUT/tjpgd.o" -o "$OUT/preview" -lm
"$OUT/preview" main/assets/builtin.ttf "$OUT" 2> "$OUT/stderr.txt" || { cat "$OUT/stderr.txt"; exit 1; }
if grep -q "missing glyph" "$OUT/stderr.txt"; then
    echo "missing glyphs:"; grep "missing glyph" "$OUT/stderr.txt" | sort | uniq -c
fi
grep -v "missing glyph" "$OUT/stderr.txt" || true
if $PY -c "import PIL" 2>/dev/null; then
    $PY - "$OUT" <<'PYEOF'
import sys, glob
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/*.pgm")):
    Image.open(p).save(p[:-4] + ".png")
PYEOF
fi
