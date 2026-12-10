// 米音风格预设（10 段图示 EQ 的 dB 值 + 低音/高音搁架 + 前级）
// 说明：这些是在 6 颗 CS35L43 扬声器、无实测校准条件下的"启发式"起始曲线，
//       目标是接近 MIUI/HyperOS「声音效果」里那几档听感，而不是精确复刻。
//       真机上可以按 README 的"调音"章节用扫频/粉噪微调后保存为用户预设。
#pragma once

#include <cstddef>

namespace shengsound {

struct Preset {
    const wchar_t* name;      // 界面显示名
    const char*    id;        // 配置文件里的 id
    double bandGainDb[10];
    double bassDb;
    double trebleDb;
    double preampDb;
    bool   limiter;
    bool   speakerProtect;
};

inline const Preset kPresets[] = {
    {L"原声（平直）", "flat",
     {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 0.0, 0.0, 0.0, true, true},

    {L"音乐", "music",
     {2.0, 1.5, 0.5, -0.5, -0.5, 0.0, 1.0, 1.5, 1.0, 0.5}, 1.5, 1.0, -3.0, true, true},

    {L"人声", "vocal",
     {-3.0, -3.0, -2.0, 0.0, 1.5, 2.5, 2.5, 1.5, 0.0, -1.0}, 0.0, 0.0, -4.0, true, true},

    {L"电影", "movie",
     {4.0, 3.0, 1.5, 0.0, -1.0, 0.0, 1.0, 2.0, 2.5, 2.0}, 3.0, 1.5, -6.0, true, true},

    {L"游戏", "game",
     {1.0, 2.0, 1.0, -1.0, -1.0, 0.5, 2.0, 3.0, 2.0, 0.5}, 1.0, 1.0, -4.0, true, true},

    {L"低音增强", "bass",
     {5.0, 4.0, 2.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5, 0.0}, 3.0, 0.0, -8.0, true, true},

    {L"夜间", "night",
     {-6.0, -4.0, -2.0, 0.0, 1.0, 2.0, 2.0, 1.0, 0.0, -1.0}, 0.0, 0.0, -3.0, true, true},
};

inline constexpr size_t kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

inline const Preset& DefaultPreset() { return kPresets[1]; }  // 音乐

inline int FindPresetById(const char* id) {
    if (!id) return -1;
    for (size_t i = 0; i < kPresetCount; ++i) {
        const char* p = kPresets[i].id;
        const char* q = id;
        while (*p && *p == *q) { ++p; ++q; }
        if (*p == 0 && *q == 0) return static_cast<int>(i);
    }
    return -1;
}

}  // namespace shengsound
