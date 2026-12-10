// ShengSound 界面程序
//
// 全自绘（GDI+）的深色 Material 风格界面，零第三方依赖：
//   * 预设胶囊（米音风格分段选择）
//   * 深色卡片 + 圆角 + 渐变频响曲线
//   * 自绘垂直/水平滑块（拖动即时改 EQ）
//   * 开关式药丸按钮
// 所有改动 400ms 后自动写入 C:\ProgramData\ShengSound\profile.ini，
// audiodg 里的 APO 约 0.5 秒内自动加载，不需要重启音频服务。
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "config.h"
#include "eq_engine.h"
#include "presets.h"

#pragma comment(lib, "gdiplus.lib")

using namespace shengsound;

namespace {

// ---------------------------------------------------------------------------
// 主题（Material 深色）
// ---------------------------------------------------------------------------
const Gdiplus::Color kBg       (255, 14, 16, 20);
const Gdiplus::Color kCard     (255, 24, 27, 34);
const Gdiplus::Color kCard2    (255, 32, 36, 45);
const Gdiplus::Color kText     (255, 230, 233, 239);
const Gdiplus::Color kDim      (255, 138, 147, 165);
const Gdiplus::Color kAccent   (255, 77, 163, 255);
const Gdiplus::Color kAccent2  (255, 124, 92, 255);
const Gdiplus::Color kTrack    (255, 45, 51, 62);
const Gdiplus::Color kGood     (255, 74, 222, 128);

constexpr float kW = 920.0f;
constexpr float kH = 720.0f;
constexpr int   kTimerAnim = 1;
constexpr int   kTimerSave = 2;

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------
HWND   g_hwnd = nullptr;
float  g_scale = 1.0f;
HDC    g_memDC = nullptr;
HBITMAP g_memBmp = nullptr;
int    g_memW = 0, g_memH = 0;

RuntimeConfig g_cfg;
Chain         g_chain;
bool          g_chainDirty = true;
bool          g_dirty = false;

int   g_hoverBand = -1;
int   g_hoverChip = -1;
int   g_hoverToggle = -1;   // 0=旁通 1=限制器 2=保护 3=重置
int   g_dragBand = -1;      // -1 无; 0..9 频段; 10 低音; 11 高音; 12 前级

Gdiplus::Font* g_fontTitle = nullptr;
Gdiplus::Font* g_fontBody = nullptr;
Gdiplus::Font* g_fontSmall = nullptr;
Gdiplus::Font* g_fontChip = nullptr;

// 逻辑坐标 -> 像素
inline int   S(float v) { return static_cast<int>(std::lround(v * g_scale)); }
inline float Sf(float v) { return v * g_scale; }
inline Gdiplus::RectF Rf(float x, float y, float w, float h) {
    return Gdiplus::RectF(Sf(x), Sf(y), Sf(w), Sf(h));
}

// ---------------------------------------------------------------------------
// 布局（逻辑坐标）
// ---------------------------------------------------------------------------
struct Layout {
    Gdiplus::RectF chip[kPresetCount];
    Gdiplus::RectF toggleBypass, toggleLimiter, toggleProtect, btnReset;
    Gdiplus::RectF band[kNumBands];   // 竖直滑轨区域
    Gdiplus::RectF bass, treble, preamp;  // 水平滑轨区域
    Gdiplus::RectF curve;
};
Layout g_layout;

float BandCenterX(int i) { return 74.0f + 88.0f * i; }

void LayoutUi() {
    g_layout.curve = Rf(40, 216, 840, 140);

    for (int i = 0; i < kNumBands; ++i) {
        g_layout.band[i] = Rf(BandCenterX(i) - 12, 400, 24, 132);
    }
    g_layout.bass   = Rf(44, 612, 240, 18);
    g_layout.treble = Rf(324, 612, 240, 18);
    g_layout.preamp = Rf(604, 612, 240, 18);

    const float chipW = 116.0f, gap = 8.0f;
    for (size_t i = 0; i < kPresetCount; ++i) {
        g_layout.chip[i] = Rf(40 + (chipW + gap) * i, 112, chipW, 44);
    }

    g_layout.toggleBypass  = Rf(752, 22, 148, 32);
    g_layout.toggleLimiter = Rf(44, 650, 200, 32);
    g_layout.toggleProtect = Rf(264, 650, 200, 32);
    g_layout.btnReset      = Rf(484, 650, 140, 32);
}

// ---------------------------------------------------------------------------
// 绘制工具
// ---------------------------------------------------------------------------
void AddRoundRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
    float d = radius * 2.0f;
    if (d > r.Width)  d = r.Width;
    if (d > r.Height) d = r.Height;
    if (d <= 0.5f) { path.AddRectangle(r); return; }
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRound(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
               const Gdiplus::Color& c) {
    Gdiplus::GraphicsPath p;
    AddRoundRect(p, r, radius);
    Gdiplus::SolidBrush b(c);
    g.FillPath(&b, &p);
}

void DrawStr(Gdiplus::Graphics& g, const wchar_t* text, Gdiplus::Font* font,
              const Gdiplus::RectF& r, const Gdiplus::Color& c,
              Gdiplus::StringAlignment halign = Gdiplus::StringAlignmentNear) {
    Gdiplus::SolidBrush b(c);
    Gdiplus::StringFormat f;
    f.SetAlignment(halign);
    f.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    f.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    g.DrawString(text, -1, font, r, &f, &b);
}

const wchar_t* FreqLabel(int i) {
    static const wchar_t* labels[kNumBands] = {L"31.5", L"63", L"125", L"250", L"500",
                                               L"1k", L"2k", L"4k", L"8k", L"16k"};
    return labels[i];
}

// dB -> 0..1（-12 .. +12）
float DbNorm(double db) {
    float t = static_cast<float>((db + 12.0) / 24.0);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return t;
}
double NormToDb(float t) { return -12.0 + 24.0 * static_cast<double>(t); }

float PreampNorm(double db) {
    float t = static_cast<float>((db + 30.0) / 30.0);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return t;
}
double PreampNormToDb(float t) { return -30.0 + 30.0 * static_cast<double>(t); }

// ---------------------------------------------------------------------------
// 主要绘制
// ---------------------------------------------------------------------------
void DrawCurve(Gdiplus::Graphics& g, const Gdiplus::RectF& card) {
    FillRound(g, card, Sf(16), kCard);
    DrawStr(g, L"频响曲线", g_fontSmall, Rf(40, 196, 200, 20), kDim);

    if (g_chainDirty) {
        g_chain = BuildChain(48000.0, g_cfg.params);
        g_chainDirty = false;
    }

    const Gdiplus::RectF r = g_layout.curve;
    // 背景
    FillRound(g, r, Sf(8), Gdiplus::Color(255, 18, 21, 27));

    // 网格：频段竖线 + 0dB 横线
    Gdiplus::Pen grid(Gdiplus::Color(255, 40, 45, 55), Sf(1));
    const double gridFreq[kNumBands] = {31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
    for (int i = 0; i < kNumBands; ++i) {
        const double t = (std::log10(gridFreq[i]) - std::log10(20.0)) /
                         (std::log10(20000.0) - std::log10(20.0));
        const float x = r.X + static_cast<float>(t) * r.Width;
        g.DrawLine(&grid, x, r.Y + Sf(4), x, r.Y + r.Height - Sf(4));
    }
    const float zeroY = r.Y + r.Height * 0.5f;
    g.DrawLine(&grid, r.X, zeroY, r.X + r.Width, zeroY);

    // 曲线
    const int N = 160;
    Gdiplus::PointF pts[N];
    for (int i = 0; i < N; ++i) {
        const double t = static_cast<double>(i) / (N - 1);
        const double f = 20.0 * std::pow(1000.0, t);
        double db = ChainMagnitudeDb(g_chain, 48000.0, f);
        if (db < -24.0) db = -24.0;
        if (db > 12.0) db = 12.0;
        const float y = r.Y + static_cast<float>((12.0 - db) / 36.0) * r.Height;
        pts[i] = Gdiplus::PointF(r.X + static_cast<float>(t) * r.Width, y);
    }

    // 曲线下方渐变填充
    {
        Gdiplus::GraphicsPath area;
        area.AddLines(pts, N);
        area.AddLine(pts[N - 1].X, r.Y + r.Height, pts[0].X, r.Y + r.Height);
        area.CloseFigure();
        Gdiplus::LinearGradientBrush fill(
            Gdiplus::RectF(r.X, r.Y, r.Width, r.Height),
            Gdiplus::Color(110, 77, 163, 255), Gdiplus::Color(0, 77, 163, 255),
            Gdiplus::LinearGradientModeVertical);
        g.FillPath(&fill, &area);
    }

    Gdiplus::LinearGradientBrush line(r, kAccent, kAccent2, Gdiplus::LinearGradientModeHorizontal);
    Gdiplus::Pen pen(&line, Sf(2.5f));
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    g.DrawLines(&pen, pts, N);
    pen.SetColor(kAccent);
}

void DrawBandSlider(Gdiplus::Graphics& g, int i, double value) {
    const Gdiplus::RectF area = g_layout.band[i];
    const float cx = area.X + area.Width * 0.5f;
    const float top = area.Y;
    const float bot = area.Y + area.Height;
    const float mid = (top + bot) * 0.5f;

    // 滑轨
    FillRound(g, Gdiplus::RectF(cx - Sf(2), top, Sf(4), area.Height), Sf(2), kTrack);

    // 从 0dB 到当前值的高亮
    const float y = bot - DbNorm(value) * area.Height;
    const float y0 = mid;
    if (std::fabs(y - y0) > 0.5f) {
        const float ya = (y < y0) ? y : y0;
        const float yb = (y < y0) ? y0 : y;
        FillRound(g, Gdiplus::RectF(cx - Sf(2), ya, Sf(4), yb - ya), Sf(2), kAccent);
    }

    // 拇指
    const bool hot = (g_dragBand == i) || (g_hoverBand == i);
    const float radius = hot ? Sf(9) : Sf(7.5f);
    Gdiplus::SolidBrush halo(hot ? Gdiplus::Color(60, 77, 163, 255) : Gdiplus::Color(28, 77, 163, 255));
    g.FillEllipse(&halo, cx - radius * 2.2f, y - radius * 2.2f, radius * 4.4f, radius * 4.4f);
    Gdiplus::SolidBrush thumb(Gdiplus::Color(255, 250, 252, 255));
    g.FillEllipse(&thumb, cx - radius, y - radius, radius * 2, radius * 2);

    // 标签
    wchar_t buf[32];
    swprintf_s(buf, L"%s", FreqLabel(i));
    DrawStr(g, buf, g_fontSmall, Rf(area.X - 20, bot + 6, 64, 18),
             hot ? kText : kDim, Gdiplus::StringAlignmentCenter);

    if (hot) {
        swprintf_s(buf, L"%+.1f", value);
        DrawStr(g, buf, g_fontSmall, Rf(area.X - 20, bot + 26, 64, 18), kAccent,
                 Gdiplus::StringAlignmentCenter);
    }
}

void DrawHSlider(Gdiplus::Graphics& g, const Gdiplus::RectF& area, float norm,
                 bool hot, const Gdiplus::Color& accent) {
    const float cy = area.Y + area.Height * 0.5f;
    FillRound(g, Gdiplus::RectF(area.X, cy - Sf(2), area.Width, Sf(4)), Sf(2), kTrack);
    const float x = area.X + norm * area.Width;
    FillRound(g, Gdiplus::RectF(area.X, cy - Sf(2), x - area.X, Sf(4)), Sf(2), accent);

    const float radius = hot ? Sf(9) : Sf(7.5f);
    Gdiplus::SolidBrush halo(hot ? Gdiplus::Color(60, 77, 163, 255) : Gdiplus::Color(28, 77, 163, 255));
    g.FillEllipse(&halo, x - radius * 2.2f, cy - radius * 2.2f, radius * 4.4f, radius * 4.4f);
    Gdiplus::SolidBrush thumb(Gdiplus::Color(255, 250, 252, 255));
    g.FillEllipse(&thumb, x - radius, cy - radius, radius * 2, radius * 2);
}

void DrawPill(Gdiplus::Graphics& g, const Gdiplus::RectF& r, const wchar_t* label,
              bool on, bool hot) {
    const Gdiplus::Color bg = on ? Gdiplus::Color(255, 34, 68, 120)
                                 : (hot ? kCard2 : Gdiplus::Color(255, 28, 32, 40));
    FillRound(g, r, r.Height * 0.5f, bg);
    Gdiplus::GraphicsPath border;
    AddRoundRect(border, r, r.Height * 0.5f);
    Gdiplus::Pen pen(on ? kAccent : Gdiplus::Color(255, 52, 58, 70), Sf(1.2f));
    g.DrawPath(&pen, &border);

    // 左侧状态点
    Gdiplus::SolidBrush dot(on ? kGood : Gdiplus::Color(255, 90, 98, 112));
    const float cx = r.X + Sf(16);
    const float cy = r.Y + r.Height * 0.5f;
    g.FillEllipse(&dot, cx - Sf(3.5f), cy - Sf(3.5f), Sf(7), Sf(7));

    DrawStr(g, label, g_fontBody, Gdiplus::RectF(r.X + Sf(28), r.Y, r.Width - Sf(36), r.Height),
             on ? kText : kDim);
}

void DrawUi(Gdiplus::Graphics& g, int w, int h) {
    // 背景渐变
    {
        Gdiplus::LinearGradientBrush bg(Gdiplus::RectF(0, 0, static_cast<float>(w), static_cast<float>(h)),
                                        Gdiplus::Color(255, 16, 18, 24),
                                        Gdiplus::Color(255, 10, 11, 15),
                                        Gdiplus::LinearGradientModeVertical);
        g.FillRectangle(&bg, 0, 0, w, h);
    }

    DrawStr(g, L"ShengSound", g_fontTitle, Rf(24, 12, 300, 34), kText);
    DrawStr(g, L"米音风格声音效果 · 系统级均衡器", g_fontSmall, Rf(26, 44, 400, 18), kDim);

    // 旁通
    DrawPill(g, g_layout.toggleBypass, L"旁通", g_cfg.params.bypass, g_hoverToggle == 0);

    // 预设卡片
    FillRound(g, Rf(20, 80, 880, 96), Sf(16), kCard);
    DrawStr(g, L"预设", g_fontSmall, Rf(40, 88, 100, 18), kDim);
    for (size_t i = 0; i < kPresetCount; ++i) {
        const bool sel = (FindPresetById(g_cfg.presetId) == static_cast<int>(i));
        const bool hot = (g_hoverChip == static_cast<int>(i));
        const Gdiplus::RectF r = g_layout.chip[i];
        FillRound(g, r, r.Height * 0.5f,
                  sel ? Gdiplus::Color(255, 36, 74, 128)
                      : (hot ? Gdiplus::Color(255, 38, 43, 53) : Gdiplus::Color(255, 30, 34, 43)));
        if (sel) {
            Gdiplus::GraphicsPath p;
            AddRoundRect(p, r, r.Height * 0.5f);
            Gdiplus::Pen pen(kAccent, Sf(1.4f));
            g.DrawPath(&pen, &p);
        }
        DrawStr(g, kPresets[i].name, g_fontChip, r, sel ? kText : kDim,
                 Gdiplus::StringAlignmentCenter);
    }

    DrawCurve(g, Rf(20, 188, 880, 180));

    // 10 段
    DrawStr(g, L"10 段均衡", g_fontSmall, Rf(40, 372, 200, 18), kDim);
    for (int i = 0; i < kNumBands; ++i) {
        DrawBandSlider(g, i, g_cfg.params.bandGainDb[i]);
    }

    // 底部卡片
    FillRound(g, Rf(20, 576, 880, 124), Sf(16), kCard);

    wchar_t buf[64];

    swprintf_s(buf, L"低音   %+.1f dB", g_cfg.params.bassDb);
    DrawStr(g, buf, g_fontSmall, Rf(44, 590, 240, 18), kDim);
    DrawHSlider(g, g_layout.bass, DbNorm(g_cfg.params.bassDb), g_dragBand == 10, kAccent);

    swprintf_s(buf, L"高音   %+.1f dB", g_cfg.params.trebleDb);
    DrawStr(g, buf, g_fontSmall, Rf(324, 590, 240, 18), kDim);
    DrawHSlider(g, g_layout.treble, DbNorm(g_cfg.params.trebleDb), g_dragBand == 11, kAccent);

    swprintf_s(buf, L"前级   %+.1f dB", g_cfg.params.preampDb);
    DrawStr(g, buf, g_fontSmall, Rf(604, 590, 240, 18), kDim);
    DrawHSlider(g, g_layout.preamp, PreampNorm(g_cfg.params.preampDb), g_dragBand == 12, kAccent2);

    DrawPill(g, g_layout.toggleLimiter, L"峰值限制器", g_cfg.params.limiter, g_hoverToggle == 1);
    DrawPill(g, g_layout.toggleProtect, L"扬声器保护", g_cfg.params.speakerProtect, g_hoverToggle == 2);

    // 恢复默认按钮
    {
        const Gdiplus::RectF r = g_layout.btnReset;
        FillRound(g, r, r.Height * 0.5f,
                  g_hoverToggle == 3 ? Gdiplus::Color(255, 44, 50, 62) : Gdiplus::Color(255, 32, 36, 45));
        DrawStr(g, L"恢复默认", g_fontBody, r, kDim, Gdiplus::StringAlignmentCenter);
    }

    // 状态栏
    wchar_t status[600];
    swprintf_s(status, L"%s    ·    %s",
               g_dirty ? L"正在保存…" : L"实时生效",
               ConfigPath().c_str());
    DrawStr(g, status, g_fontSmall, Rf(40, 700, 860, 16), Gdiplus::Color(255, 96, 104, 118));
}

// ---------------------------------------------------------------------------
// 命中测试 / 交互
// ---------------------------------------------------------------------------
bool Hit(const Gdiplus::RectF& r, int x, int y) {
    return x >= r.X && x <= r.X + r.Width && y >= r.Y && y <= r.Y + r.Height;
}

int HitToggle(int x, int y) {
    if (Hit(g_layout.toggleBypass, x, y))  return 0;
    if (Hit(g_layout.toggleLimiter, x, y)) return 1;
    if (Hit(g_layout.toggleProtect, x, y)) return 2;
    if (Hit(g_layout.btnReset, x, y))      return 3;
    return -1;
}

int HitBand(int x, int y) {
    for (int i = 0; i < kNumBands; ++i) {
        Gdiplus::RectF area = g_layout.band[i];
        area.X -= Sf(22);
        area.Width += Sf(44);
        area.Y -= Sf(10);
        area.Height += Sf(30);
        if (Hit(area, x, y)) return i;
    }
    return -1;
}

int HitH(int x, int y) {
    Gdiplus::RectF a = g_layout.bass;
    a.Y -= Sf(12); a.Height += Sf(24); a.X -= Sf(8); a.Width += Sf(16);
    if (Hit(a, x, y)) return 10;
    a = g_layout.treble;
    a.Y -= Sf(12); a.Height += Sf(24); a.X -= Sf(8); a.Width += Sf(16);
    if (Hit(a, x, y)) return 11;
    a = g_layout.preamp;
    a.Y -= Sf(12); a.Height += Sf(24); a.X -= Sf(8); a.Width += Sf(16);
    if (Hit(a, x, y)) return 12;
    return -1;
}

void MarkDirty() {
    g_chainDirty = true;
    g_dirty = true;
    SetTimer(g_hwnd, kTimerSave, 400, nullptr);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ApplyDragValue(int x, int y) {
    if (g_dragBand < 0) return;
    if (g_dragBand < kNumBands) {
        const Gdiplus::RectF area = g_layout.band[g_dragBand];
        const float t = 1.0f - (static_cast<float>(y) - area.Y) / area.Height;
        double db = NormToDb(t);
        db = std::round(db * 2.0) / 2.0;   // 0.5 dB 步进
        if (db < -12.0) db = -12.0;
        if (db > 12.0) db = 12.0;
        g_cfg.params.bandGainDb[g_dragBand] = db;
        // 手动改动后进入"自定义"
        std::snprintf(g_cfg.presetId, sizeof(g_cfg.presetId), "custom");
    } else if (g_dragBand == 10 || g_dragBand == 11) {
        const Gdiplus::RectF area = (g_dragBand == 10) ? g_layout.bass : g_layout.treble;
        const float t = (static_cast<float>(x) - area.X) / area.Width;
        double db = std::round(NormToDb(t) * 2.0) / 2.0;
        if (db < -12.0) db = -12.0;
        if (db > 12.0) db = 12.0;
        if (g_dragBand == 10) g_cfg.params.bassDb = db;
        else                  g_cfg.params.trebleDb = db;
        std::snprintf(g_cfg.presetId, sizeof(g_cfg.presetId), "custom");
    } else if (g_dragBand == 12) {
        const Gdiplus::RectF area = g_layout.preamp;
        const float t = (static_cast<float>(x) - area.X) / area.Width;
        double db = std::round(PreampNormToDb(t) * 2.0) / 2.0;
        if (db < -30.0) db = -30.0;
        if (db > 0.0) db = 0.0;
        g_cfg.params.preampDb = db;
        std::snprintf(g_cfg.presetId, sizeof(g_cfg.presetId), "custom");
    }
    MarkDirty();
}

void SaveNow() {
    if (!g_dirty) return;
    if (SaveConfig(g_cfg)) {
        g_dirty = false;
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}

void SelectPreset(int index) {
    if (index < 0 || index >= static_cast<int>(kPresetCount)) return;
    const Preset& p = kPresets[index];
    for (int i = 0; i < kNumBands; ++i) g_cfg.params.bandGainDb[i] = p.bandGainDb[i];
    g_cfg.params.bassDb         = p.bassDb;
    g_cfg.params.trebleDb       = p.trebleDb;
    g_cfg.params.preampDb       = p.preampDb;
    g_cfg.params.limiter        = p.limiter;
    g_cfg.params.speakerProtect = p.speakerProtect;
    g_cfg.params.bypass         = false;
    std::snprintf(g_cfg.presetId, sizeof(g_cfg.presetId), "%s", p.id);
    MarkDirty();
}

// ---------------------------------------------------------------------------
// 窗口过程
// ---------------------------------------------------------------------------
void CreateFonts() {
    const float s = g_scale;
    Gdiplus::FontFamily family(L"Microsoft YaHei UI");
    if (!family.IsAvailable()) {
        Gdiplus::FontFamily fallback(L"Microsoft YaHei");
        g_fontTitle = new Gdiplus::Font(&fallback, 22.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        g_fontBody  = new Gdiplus::Font(&fallback, 14.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        g_fontSmall = new Gdiplus::Font(&fallback, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        g_fontChip  = new Gdiplus::Font(&fallback, 13.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        return;
    }
    g_fontTitle = new Gdiplus::Font(&family, 22.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    g_fontBody  = new Gdiplus::Font(&family, 14.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    g_fontSmall = new Gdiplus::Font(&family, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    g_fontChip  = new Gdiplus::Font(&family, 13.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
}

void FreeFonts() {
    delete g_fontTitle; g_fontTitle = nullptr;
    delete g_fontBody;  g_fontBody = nullptr;
    delete g_fontSmall; g_fontSmall = nullptr;
    delete g_fontChip;  g_fontChip = nullptr;
}

void EnsureBackBuffer(HWND hwnd, int w, int h) {
    if (g_memDC && g_memW == w && g_memH == h) return;
    if (g_memDC) {
        DeleteDC(g_memDC);
        DeleteObject(g_memBmp);
        g_memDC = nullptr;
        g_memBmp = nullptr;
    }
    HDC screen = GetDC(hwnd);
    g_memDC = CreateCompatibleDC(screen);
    g_memBmp = CreateCompatibleBitmap(screen, w, h);
    SelectObject(g_memDC, g_memBmp);
    ReleaseDC(hwnd, screen);
    g_memW = w;
    g_memH = h;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        const UINT dpi = GetDpiForWindow(hwnd);
        g_scale = (dpi > 0) ? static_cast<float>(dpi) / 96.0f : 1.0f;
        CreateFonts();
        LayoutUi();
        g_cfg = ConfigExists() ? LoadConfig() : DefaultConfig();
        g_chain = BuildChain(48000.0, g_cfg.params);
        g_chainDirty = false;
        return 0;
    }

    case WM_DPICHANGED: {
        g_scale = static_cast<float>(HIWORD(wParam)) / 96.0f;
        FreeFonts();
        CreateFonts();
        LayoutUi();
        const RECT* pr = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, pr->left, pr->top,
                     pr->right - pr->left, pr->bottom - pr->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_SIZE:
        LayoutUi();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int w = rc.right, h = rc.bottom;
        if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return 0; }
        EnsureBackBuffer(hwnd, w, h);
        {
            Gdiplus::Graphics g(g_memDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            DrawUi(g, w, h);
        }
        BitBlt(hdc, 0, 0, w, h, g_memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        if (g_dragBand >= 0) { ApplyDragValue(x, y); return 0; }

        int hb = HitBand(x, y);
        if (hb < 0) hb = HitH(x, y);
        int hc = -1;
        for (size_t i = 0; i < kPresetCount; ++i) {
            if (Hit(g_layout.chip[i], x, y)) { hc = static_cast<int>(i); break; }
        }
        const int ht = HitToggle(x, y);
        if (hb != g_hoverBand || hc != g_hoverChip || ht != g_hoverToggle) {
            g_hoverBand = hb;
            g_hoverChip = hc;
            g_hoverToggle = ht;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);

        for (size_t i = 0; i < kPresetCount; ++i) {
            if (Hit(g_layout.chip[i], x, y)) { SelectPreset(static_cast<int>(i)); return 0; }
        }
        const int ht = HitToggle(x, y);
        if (ht == 0) { g_cfg.params.bypass = !g_cfg.params.bypass; MarkDirty(); return 0; }
        if (ht == 1) { g_cfg.params.limiter = !g_cfg.params.limiter; MarkDirty(); return 0; }
        if (ht == 2) { g_cfg.params.speakerProtect = !g_cfg.params.speakerProtect; MarkDirty(); return 0; }
        if (ht == 3) { SelectPreset(1); return 0; }

        int band = HitBand(x, y);
        if (band < 0) band = HitH(x, y);
        if (band >= 0) {
            g_dragBand = band;
            SetCapture(hwnd);
            ApplyDragValue(x, y);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (g_dragBand >= 0) {
            g_dragBand = -1;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        int band = HitBand(pt.x, pt.y);
        if (band < 0) band = HitH(pt.x, pt.y);
        if (band >= 0) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
            g_dragBand = band;
            // 用水平/竖直的当前值加减 0.5 dB
            if (band < kNumBands || band == 10 || band == 11) {
                double* v = nullptr;
                if (band < kNumBands) v = &g_cfg.params.bandGainDb[band];
                else if (band == 10) v = &g_cfg.params.bassDb;
                else v = &g_cfg.params.trebleDb;
                *v += 0.5 * delta;
                if (*v < -12.0) *v = -12.0;
                if (*v > 12.0) *v = 12.0;
            } else {
                g_cfg.params.preampDb += 0.5 * delta;
                if (g_cfg.params.preampDb < -30.0) g_cfg.params.preampDb = -30.0;
                if (g_cfg.params.preampDb > 0.0) g_cfg.params.preampDb = 0.0;
            }
            std::snprintf(g_cfg.presetId, sizeof(g_cfg.presetId), "custom");
            g_dragBand = -1;
            MarkDirty();
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kTimerSave) {
            KillTimer(hwnd, kTimerSave);
            SaveNow();
            return 0;
        }
        break;

    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            const bool over = HitBand(pt.x, pt.y) >= 0 || HitH(pt.x, pt.y) >= 0 ||
                              HitToggle(pt.x, pt.y) >= 0 ||
                              (g_hoverChip >= 0);
            SetCursor(LoadCursorW(nullptr, over ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    }

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
        break;

    case WM_DESTROY:
        KillTimer(hwnd, kTimerSave);
        if (g_dirty) SaveNow();
        if (g_memDC) { DeleteDC(g_memDC); DeleteObject(g_memBmp); }
        FreeFonts();
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    Gdiplus::GdiplusStartupInput gdiplusInput;
    ULONG_PTR gdiplusToken = 0;
    if (Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr) != Gdiplus::Ok) return 1;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(14, 16, 20));
    wc.lpszClassName = L"ShengSoundUI";
    if (!RegisterClassExW(&wc)) return 1;

    // 按 DPI 设置客户区大小
    const UINT dpi = GetDpiForSystem();
    const float scale = (dpi > 0) ? static_cast<float>(dpi) / 96.0f : 1.0f;
    RECT rc = {0, 0, static_cast<LONG>(kW * scale), static_cast<LONG>(kH * scale)};
    AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, FALSE, 0);

    HWND hwnd = CreateWindowExW(0, L"ShengSoundUI", L"ShengSound · 米音风格均衡器",
                                WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                rc.right - rc.left, rc.bottom - rc.top,
                                nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Gdiplus::GdiplusShutdown(gdiplusToken);
    return static_cast<int>(msg.wParam);
}
