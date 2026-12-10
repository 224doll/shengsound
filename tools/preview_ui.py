#!/usr/bin/env python3
"""把界面布局渲染成 PNG 预览图（像素级复刻 src/ui/main.cpp 的布局与配色）。

只为"先看看长什么样"，真正运行的是 C++/GDI+ 那一版。
用法: python tools/preview_ui.py  ->  docs/ui-preview.png
"""

import math
import os
import sys

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from verify_presets import (BANDS, PRESETS, build_chain, magnitude_db)  # noqa: E402

SCALE = 2
W, H = 920, 720

BG_TOP = (16, 18, 24)
BG_BOT = (10, 11, 15)
CARD = (24, 27, 34)
CARD2 = (32, 36, 45)
TEXT = (230, 233, 239)
DIM = (138, 147, 165)
ACCENT = (77, 163, 255)
ACCENT2 = (124, 92, 255)
TRACK = (45, 51, 62)
GOOD = (74, 222, 128)

FONT_PATH = r"C:\Windows\Fonts\msyh.ttc"
FONT_BOLD = r"C:\Windows\Fonts\msyhbd.ttc"


def S(v):
    return int(round(v * SCALE))


def font(size, bold=False):
    path = FONT_BOLD if bold and os.path.exists(FONT_BOLD) else FONT_PATH
    try:
        return ImageFont.truetype(path, size * SCALE)
    except Exception:
        return ImageFont.load_default()


def lerp(c1, c2, t):
    return tuple(int(c1[i] + (c2[i] - c1[i]) * t) for i in range(3))


def rounded(draw, box, radius, fill=None, outline=None, width=1):
    x0, y0, x1, y1 = [S(v) for v in box]
    r = S(radius)
    if fill:
        draw.rounded_rectangle([x0, y0, x1, y1], radius=r, fill=fill)
    if outline:
        draw.rounded_rectangle([x0, y0, x1, y1], radius=r, outline=outline, width=S(width))


def text(draw, xy, s, size, color, bold=False, anchor="lm", center_x=None):
    f = font(size, bold)
    if center_x is not None:
        draw.text((S(center_x), S(xy[1])), s, font=f, fill=color, anchor="mm")
    else:
        draw.text((S(xy[0]), S(xy[1])), s, font=f, fill=color, anchor=anchor)


def band_center_x(i):
    return 74.0 + 88.0 * i


def main():
    img = Image.new("RGB", (W * SCALE, H * SCALE), BG_BOT)
    draw = ImageDraw.Draw(img)

    # 背景竖向渐变
    for y in range(H * SCALE):
        t = y / (H * SCALE - 1)
        draw.line([(0, y), (W * SCALE, y)], fill=lerp(BG_TOP, BG_BOT, t))

    preset = PRESETS["music"]
    name, bands, bass, treble, preamp = preset
    filters, g = build_chain(bands, bass, treble, preamp)

    # 标题
    text(draw, (24, 26), "ShengSound", 24, TEXT, bold=True)
    text(draw, (26, 52), "米音风格声音效果 · 系统级均衡器", 12, DIM)

    # 旁通药丸
    rounded(draw, (752, 22, 900, 54), 16, fill=(28, 32, 40), outline=(52, 58, 70), width=1.2)
    draw.ellipse([S(752 + 12), S(38 - 3.5), S(752 + 19), S(38 + 3.5)], fill=(90, 98, 112))
    text(draw, (790, 38), "旁通", 14, DIM)

    # 预设卡片
    rounded(draw, (20, 80, 900, 176), 16, fill=CARD)
    text(draw, (40, 96), "预设", 12, DIM)
    for i in range(7):
        x0 = 40 + 124 * i
        sel = (i == 1)
        fill = (36, 74, 128) if sel else (30, 34, 43)
        rounded(draw, (x0, 112, x0 + 116, 156), 22, fill=fill,
                outline=ACCENT if sel else None, width=1.4)
        text(draw, (0, 134), PRESETS[list(PRESETS)[i]][0], 13, TEXT if sel else DIM, center_x=x0 + 58)

    # 频响卡片
    rounded(draw, (20, 188, 900, 368), 16, fill=CARD)
    text(draw, (40, 206), "频响曲线", 12, DIM)
    cx0, cy0, cx1, cy1 = 40, 216, 880, 356
    rounded(draw, (cx0, cy0, cx1, cy1), 8, fill=(18, 21, 27))

    def x_of(f):
        t = (math.log10(f) - math.log10(20.0)) / (math.log10(20000.0) - math.log10(20.0))
        return S(cx0 + t * (cx1 - cx0))

    def y_of(db):
        db = max(-24.0, min(12.0, db))
        return S(cy0 + (12.0 - db) / 36.0 * (cy1 - cy0))

    for f in BANDS:
        draw.line([(x_of(f), S(cy0 + 4)), (x_of(f), S(cy1 - 4))], fill=(40, 45, 55))
    draw.line([(S(cx0), y_of(0)), (S(cx1), y_of(0))], fill=(58, 64, 76))

    pts = []
    f = 20.0
    while f <= 20000.0:
        pts.append((x_of(f), y_of(magnitude_db(filters, g, f))))
        f *= 1.03
    pts.append((x_of(20000.0), y_of(magnitude_db(filters, g, 20000.0))))

    overlay = Image.new("RGBA", img.size, (0, 0, 0, 0))
    od = ImageDraw.Draw(overlay)
    od.polygon(pts + [(pts[-1][0], S(cy1)), (pts[0][0], S(cy1))], fill=(77, 163, 255, 60))
    img.paste(Image.alpha_composite(img.convert("RGBA"), overlay).convert("RGB"), (0, 0))
    draw = ImageDraw.Draw(img)
    draw.line(pts, fill=ACCENT, width=S(2.5), joint="curve")

    # 10 段
    text(draw, (40, 382), "10 段均衡", 12, DIM)
    for i in range(10):
        cx = band_center_x(i)
        top, bot = 400, 532
        rounded(draw, (cx - 2, top, cx + 2, bot), 2, fill=TRACK)
        mid = (top + bot) / 2
        val = bands[i]
        y = bot - (val + 12) / 24 * (bot - top)
        if abs(y - mid) > 0.5:
            rounded(draw, (cx - 2, min(y, mid), cx + 2, max(y, mid)), 2, fill=ACCENT)
        r = 7.5
        draw.ellipse([S(cx - r * 2.2), S(y - r * 2.2), S(cx + r * 2.2), S(y + r * 2.2)],
                     fill=(77, 163, 255, 26))
        draw.ellipse([S(cx - r), S(y - r), S(cx + r), S(y + r)], fill=(250, 252, 255))
        label = f"{BANDS[i]/1000:g}k" if BANDS[i] >= 1000 else f"{BANDS[i]:g}"
        text(draw, (0, bot + 18), label, 12, DIM, center_x=cx)

    # 底部卡片
    rounded(draw, (20, 576, 900, 700), 16, fill=CARD)

    def h_slider(x0, y, w, norm, color=ACCENT):
        rounded(draw, (x0, y - 2, x0 + w, y + 2), 2, fill=TRACK)
        x = x0 + norm * w
        rounded(draw, (x0, y - 2, x, y + 2), 2, fill=color)
        r = 7.5
        draw.ellipse([S(x - r * 2.2), S(y - r * 2.2), S(x + r * 2.2), S(y + r * 2.2)],
                     fill=(77, 163, 255, 26))
        draw.ellipse([S(x - r), S(y - r), S(x + r), S(y + r)], fill=(250, 252, 255))

    text(draw, (44, 599), f"低音   {bass:+.1f} dB", 12, DIM)
    h_slider(44, 621, 240, (bass + 12) / 24)

    text(draw, (324, 599), f"高音   {treble:+.1f} dB", 12, DIM)
    h_slider(324, 621, 240, (treble + 12) / 24)

    text(draw, (604, 599), f"前级   {preamp:+.1f} dB", 12, DIM)
    h_slider(604, 621, 240, (preamp + 30) / 30, ACCENT2)

    # 药丸开关
    def pill(box, label, on):
        rounded(draw, box, 16, fill=(34, 68, 120) if on else (28, 32, 40),
                outline=ACCENT if on else (52, 58, 70), width=1.2)
        cy = (box[1] + box[3]) / 2
        x0 = box[0] + 16
        draw.ellipse([S(x0 - 3.5), S(cy - 3.5), S(x0 + 3.5), S(cy + 3.5)],
                     fill=GOOD if on else (90, 98, 112))
        text(draw, (box[0] + 28, cy), label, 14, TEXT if on else DIM)

    pill((44, 650, 244, 682), "峰值限制器", True)
    pill((264, 650, 464, 682), "扬声器保护", True)
    rounded(draw, (484, 650, 624, 682), 16, fill=(32, 36, 45))
    text(draw, (0, 666), "恢复默认", 14, DIM, center_x=554)

    text(draw, (40, 708), "实时生效    ·    C:\\ProgramData\\ShengSound\\profile.ini", 12, (96, 104, 118))

    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "ui-preview.png")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    img.save(out)
    print("已生成 " + os.path.normpath(out))


if __name__ == "__main__":
    main()
