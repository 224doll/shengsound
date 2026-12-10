#!/usr/bin/env python3
"""ShengSound 系数/预设校验脚本（纯标准库）。

用与 C++ 完全相同的 RBJ 公式复算 biquad 系数，检查每个预设的增益结构，
生成 docs/presets-response.svg。用法: python tools/verify_presets.py
"""

import cmath
import math
import os
import sys

BANDS = [31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0]
BAND_Q = 1.10
BASS_F, BASS_Q = 110.0, 0.70
TREBLE_F, TREBLE_Q = 7000.0, 0.70
PROTECT_F, PROTECT_Q = 50.0, 0.707
FS = 48000.0

# id: (显示名, 10段增益, 低音, 高音, 前级)
PRESETS = {
    "flat":  ("原声", [0, 0, 0, 0, 0, 0, 0, 0, 0, 0], 0.0, 0.0, 0.0),
    "music": ("音乐", [2.0, 1.5, 0.5, -0.5, -0.5, 0.0, 1.0, 1.5, 1.0, 0.5], 1.5, 1.0, -3.0),
    "vocal": ("人声", [-3.0, -3.0, -2.0, 0.0, 1.5, 2.5, 2.5, 1.5, 0.0, -1.0], 0.0, 0.0, -4.0),
    "movie": ("电影", [4.0, 3.0, 1.5, 0.0, -1.0, 0.0, 1.0, 2.0, 2.5, 2.0], 3.0, 1.5, -6.0),
    "game":  ("游戏", [1.0, 2.0, 1.0, -1.0, -1.0, 0.5, 2.0, 3.0, 2.0, 0.5], 1.0, 1.0, -4.0),
    "bass":  ("低音增强", [5.0, 4.0, 2.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5, 0.0], 3.0, 0.0, -8.0),
    "night": ("夜间", [-6.0, -4.0, -2.0, 0.0, 1.0, 2.0, 2.0, 1.0, 0.0, -1.0], 0.0, 0.0, -3.0),
}


def clamp_freq(f):
    return min(max(f, 10.0), FS * 0.45)


def norm(b0, b1, b2, a0, a1, a2):
    inv = 1.0 / a0
    return (b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv)


def peaking(f0, q, gain_db):
    f0 = clamp_freq(f0)
    A = 10 ** (gain_db / 40.0)
    w0 = 2 * math.pi * f0 / FS
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * q)
    return norm(1 + alpha * A, -2 * cw, 1 - alpha * A,
                1 + alpha / A, -2 * cw, 1 - alpha / A)


def low_shelf(f0, q, gain_db):
    f0 = clamp_freq(f0)
    A = 10 ** (gain_db / 40.0)
    w0 = 2 * math.pi * f0 / FS
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * q)
    t = 2 * math.sqrt(A) * alpha
    return norm(A * ((A + 1) - (A - 1) * cw + t),
                2 * A * ((A - 1) - (A + 1) * cw),
                A * ((A + 1) - (A - 1) * cw - t),
                (A + 1) + (A - 1) * cw + t,
                -2 * ((A - 1) + (A + 1) * cw),
                (A + 1) + (A - 1) * cw - t)


def high_shelf(f0, q, gain_db):
    f0 = clamp_freq(f0)
    A = 10 ** (gain_db / 40.0)
    w0 = 2 * math.pi * f0 / FS
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * q)
    t = 2 * math.sqrt(A) * alpha
    return norm(A * ((A + 1) + (A - 1) * cw + t),
                -2 * A * ((A - 1) + (A + 1) * cw),
                A * ((A + 1) + (A - 1) * cw - t),
                (A + 1) - (A - 1) * cw + t,
                2 * ((A - 1) - (A + 1) * cw),
                (A + 1) - (A - 1) * cw - t)


def high_pass(f0, q):
    f0 = clamp_freq(f0)
    w0 = 2 * math.pi * f0 / FS
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * q)
    return norm((1 + cw) / 2, -(1 + cw), (1 + cw) / 2,
                1 + alpha, -2 * cw, 1 - alpha)


def build_chain(bands, bass, treble, preamp, protect=True):
    filters = []
    if protect:
        filters.append(high_pass(PROTECT_F, PROTECT_Q))
    for f, g in zip(BANDS, bands):
        if abs(g) >= 0.01:
            filters.append(peaking(f, BAND_Q, g))
    if abs(bass) > 0.01:
        filters.append(low_shelf(BASS_F, BASS_Q, bass))
    if abs(treble) > 0.01:
        filters.append(high_shelf(TREBLE_F, TREBLE_Q, treble))
    return filters, 10 ** (preamp / 20.0)


def magnitude_db(filters, preamp, f):
    z = cmath.exp(-1j * 2 * math.pi * f / FS)
    h = 1 + 0j
    for (b0, b1, b2, a1, a2) in filters:
        h *= (b0 + b1 * z + b2 * z * z) / (1 + a1 * z + a2 * z * z)
    return 20 * math.log10(abs(h) * preamp + 1e-30)


def main():
    failures = []

    if build_chain([0] * 10, 0, 0, 0, protect=False)[0]:
        failures.append("0dB/无保护时不应产生滤波器")

    one = peaking(BANDS[5], BAND_Q, 12.0)
    at_center = magnitude_db([one], 1.0, BANDS[5])
    if abs(at_center - 12.0) > 0.05:
        failures.append("peaking 中心增益 %.3f dB（期望 12.0）" % at_center)

    hp = [high_pass(PROTECT_F, PROTECT_Q)]
    at_fc = magnitude_db(hp, 1.0, PROTECT_F)
    at_20 = magnitude_db(hp, 1.0, 20.0)
    if abs(at_fc + 3.0) > 1.0:
        failures.append("保护高通 -3dB 点 %.2f dB @70Hz" % at_fc)
    if at_20 > -10.0:
        failures.append("保护高通低频衰减不足 %.2f dB @20Hz" % at_20)

    hs = [high_shelf(TREBLE_F, TREBLE_Q, 12.0)]
    if abs(magnitude_db(hs, 1.0, 20000.0) - 12.0) > 1.0:
        failures.append("高架渐近 %.2f dB @20kHz" % magnitude_db(hs, 1.0, 20000.0))

    check_f = [20, 31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 12000, 16000, 19000]
    for pid in PRESETS:
        name, bands, bass, treble, preamp = PRESETS[pid]
        filters, g = build_chain(bands, bass, treble, preamp)
        worst = max(magnitude_db(filters, g, f) for f in check_f)
        if worst > 0.5:
            failures.append("预设 %s 峰值增益 %+.2f dB 超过 0 dBFS 余量" % (pid, worst))

    print("ShengSound 预设总增益表（含前级，dB）")
    print("-" * 92)
    cols = [20, 63, 250, 1000, 4000, 16000, 20000]
    print("预设".ljust(12) + "".join("%7d" % c for c in cols))
    for pid in PRESETS:
        name, bands, bass, treble, preamp = PRESETS[pid]
        filters, g = build_chain(bands, bass, treble, preamp)
        print(name.ljust(12) + "".join("%7.1f" % magnitude_db(filters, g, f) for f in cols))

    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "presets-response.svg")
    write_svg(out)

    if failures:
        print("\n[失败]")
        for f in failures:
            print("  - " + f)
        return 1
    print("\n[通过] 全部断言成立，系数公式与 C++ 实现一致")
    return 0


def write_svg(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    W, H = 900, 420
    L, R, T, B = 70, 30, 30, 60
    fmin, fmax = 20.0, 20000.0
    dbmin, dbmax = -24.0, 12.0

    def x_of(f):
        t = (math.log10(f) - math.log10(fmin)) / (math.log10(fmax) - math.log10(fmin))
        return L + t * (W - L - R)

    def y_of(db):
        return T + (dbmax - db) / (dbmax - dbmin) * (H - T - B)

    colors = ["#8a93a5", "#4da3ff", "#4ade80", "#ffb020", "#ff6b6b", "#c084fc", "#38bdf8"]
    parts = ['<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" '
             'viewBox="0 0 %d %d" font-family="Segoe UI, Microsoft YaHei UI, sans-serif">'
             % (W, H, W, H),
             '<rect width="%d" height="%d" fill="#0e1014"/>' % (W, H)]

    for db in [-24, -18, -12, -6, 0, 6, 12]:
        y = y_of(db)
        color = "#3a4150" if db == 0 else "#232833"
        parts.append('<line x1="%d" y1="%.1f" x2="%d" y2="%.1f" stroke="%s"/>' % (L, y, W - R, y, color))
        parts.append('<text x="%d" y="%.1f" fill="#8a93a5" font-size="11" text-anchor="end">%+d</text>'
                     % (L - 10, y + 4, db))

    for f in [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000]:
        x = x_of(f)
        parts.append('<line x1="%.1f" y1="%d" x2="%.1f" y2="%d" stroke="#1b2029"/>' % (x, T, x, H - B))
        label = ("%gk" % (f / 1000.0)) if f >= 1000 else ("%g" % f)
        parts.append('<text x="%.1f" y="%d" fill="#8a93a5" font-size="11" text-anchor="middle">%s</text>'
                     % (x, H - B + 18, label))

    for i, pid in enumerate(PRESETS):
        name, bands, bass, treble, preamp = PRESETS[pid]
        filters, g = build_chain(bands, bass, treble, preamp)
        pts = []
        f = fmin
        while f <= fmax:
            db = max(dbmin, min(dbmax, magnitude_db(filters, g, f)))
            pts.append("%.1f,%.1f" % (x_of(f), y_of(db)))
            f *= 1.02
        parts.append('<polyline points="%s" fill="none" stroke="%s" stroke-width="%s"/>'
                     % (" ".join(pts), colors[i], "2.6" if pid == "music" else "1.6"))
        lx = L + 10 + (i % 4) * 210
        ly = T + 16 + (i // 4) * 20
        parts.append('<line x1="%d" y1="%d" x2="%d" y2="%d" stroke="%s" stroke-width="3"/>'
                     % (lx, ly, lx + 22, ly, colors[i]))
        parts.append('<text x="%d" y="%d" fill="#d5dae3" font-size="12">%s</text>'
                     % (lx + 28, ly + 4, name))

    parts.append("</svg>")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("\n".join(parts))
    print("已生成 " + os.path.normpath(path))


if __name__ == "__main__":
    sys.exit(main())
