// 配置文件读写：C:\ProgramData\ShengSound\profile.ini
//
// 为什么不用 GetPrivateProfileString：Windows 的 profile API 会按进程缓存 INI 内容，
// 界面进程写完、audiodg 进程读到的可能还是旧值。这里直接整文件读，干净可靠。
#pragma once

#include <windows.h>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "eq_engine.h"
#include "presets.h"

namespace shengsound {

inline std::wstring ConfigDir() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L"C:\\ProgramData");
    dir += L"\\ShengSound";
    return dir;
}

inline std::wstring ConfigPath() { return ConfigDir() + L"\\profile.ini"; }

inline bool ReadWholeFile(const std::wstring& path, std::string* out) {
    if (!out) return false;
    out->clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD read = 0;
    while (ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) {
        out->append(buf, read);
    }
    CloseHandle(h);
    return true;
}

inline bool WriteWholeFile(const std::wstring& path, const std::string& data) {
    CreateDirectoryW(ConfigDir().c_str(), nullptr);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                           nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == data.size();
}

inline std::string TrimAscii(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// 极简 INI 遍历：回调 (section, key, value)
template <typename Fn>
inline void ForEachIniEntry(const std::string& text, Fn fn) {
    std::string section;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = TrimAscii(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            size_t close = line.find(']');
            section = (close == std::string::npos) ? std::string() : line.substr(1, close - 1);
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        fn(section, TrimAscii(line.substr(0, eq)), TrimAscii(line.substr(eq + 1)));
    }
}

inline double ParseDouble(const std::string& v, double def) {
    if (v.empty()) return def;
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    if (end == v.c_str()) return def;
    return d;
}

inline bool ParseBool(const std::string& v, bool def) {
    if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return def;
}

struct RuntimeConfig {
    EqParams params;
    char     presetId[32] = "music";
};

inline RuntimeConfig DefaultConfig() {
    RuntimeConfig rc;
    const Preset& p = DefaultPreset();
    for (int i = 0; i < kNumBands; ++i) rc.params.bandGainDb[i] = p.bandGainDb[i];
    rc.params.bassDb         = p.bassDb;
    rc.params.trebleDb       = p.trebleDb;
    rc.params.preampDb       = p.preampDb;
    rc.params.limiter        = p.limiter;
    rc.params.speakerProtect = p.speakerProtect;
    rc.params.bypass         = false;
    std::snprintf(rc.presetId, sizeof(rc.presetId), "%s", p.id);
    return rc;
}

inline RuntimeConfig LoadConfig() {
    RuntimeConfig rc = DefaultConfig();
    std::string text;
    if (!ReadWholeFile(ConfigPath(), &text)) return rc;

    char presetId[32] = {};
    ForEachIniEntry(text, [&](const std::string& sec, const std::string& key, const std::string& val) {
        if (sec == "general") {
            if (key == "preset") {
                std::snprintf(presetId, sizeof(presetId), "%s", val.c_str());
            } else if (key == "bypass") {
                rc.params.bypass = ParseBool(val, rc.params.bypass);
            } else if (key == "limiter") {
                rc.params.limiter = ParseBool(val, rc.params.limiter);
            } else if (key == "protect") {
                rc.params.speakerProtect = ParseBool(val, rc.params.speakerProtect);
            } else if (key == "preamp") {
                rc.params.preampDb = ParseDouble(val, rc.params.preampDb);
            } else if (key == "bass") {
                rc.params.bassDb = ParseDouble(val, rc.params.bassDb);
            } else if (key == "treble") {
                rc.params.trebleDb = ParseDouble(val, rc.params.trebleDb);
            }
        } else if (sec == "bands") {
            if (key.size() > 1 && key[0] == 'b') {
                const int idx = std::atoi(key.c_str() + 1);
                if (idx >= 0 && idx < kNumBands) {
                    rc.params.bandGainDb[idx] = ParseDouble(val, rc.params.bandGainDb[idx]);
                }
            }
        }
    });
    if (presetId[0]) std::snprintf(rc.presetId, sizeof(rc.presetId), "%s", presetId);
    return rc;
}

inline std::string BuildConfigText(const RuntimeConfig& rc) {
    std::string s;
    s += "; ShengSound 配置文件（由界面程序写入，audiodg 内的 APO 只读）\n";
    s += "[general]\n";
    char line[128];
    std::snprintf(line, sizeof(line), "preset=%s\n", rc.presetId);
    s += line;
    std::snprintf(line, sizeof(line), "bypass=%d\n", rc.params.bypass ? 1 : 0);
    s += line;
    std::snprintf(line, sizeof(line), "limiter=%d\n", rc.params.limiter ? 1 : 0);
    s += line;
    std::snprintf(line, sizeof(line), "protect=%d\n", rc.params.speakerProtect ? 1 : 0);
    s += line;
    std::snprintf(line, sizeof(line), "preamp=%.2f\n", rc.params.preampDb);
    s += line;
    std::snprintf(line, sizeof(line), "bass=%.2f\n", rc.params.bassDb);
    s += line;
    std::snprintf(line, sizeof(line), "treble=%.2f\n", rc.params.trebleDb);
    s += line;
    s += "\n[bands]\n";
    for (int i = 0; i < kNumBands; ++i) {
        std::snprintf(line, sizeof(line), "b%d=%.2f\n", i, rc.params.bandGainDb[i]);
        s += line;
    }
    return s;
}

inline bool SaveConfig(const RuntimeConfig& rc) {
    return WriteWholeFile(ConfigPath(), BuildConfigText(rc));
}

inline bool ConfigExists() {
    const std::wstring p = ConfigPath();
    const DWORD attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES;
}

// 后台监视配置文件修改时间；变化时回调（在监视线程里执行，非实时线程）
class ConfigWatcher {
public:
    using Callback = void (*)(void* ctx, const RuntimeConfig& cfg);

    bool Start(Callback cb, void* ctx) {
        cb_ = cb;
        ctx_ = ctx;
        lastWrite_ = 0;
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop_) return false;
        thread_ = CreateThread(nullptr, 0, &ConfigWatcher::ThreadProc, this, 0, nullptr);
        if (!thread_) {
            CloseHandle(stop_);
            stop_ = nullptr;
            return false;
        }
        return true;
    }

    void Stop() {
        if (stop_) SetEvent(stop_);
        if (thread_) {
            WaitForSingleObject(thread_, 2000);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        if (stop_) {
            CloseHandle(stop_);
            stop_ = nullptr;
        }
    }

    ~ConfigWatcher() { Stop(); }

private:
    static DWORD WINAPI ThreadProc(LPVOID self) {
        return static_cast<ConfigWatcher*>(self)->Run();
    }

    DWORD Run() {
        // 立即加载一次
        Fire();
        while (WaitForSingleObject(stop_, 400) == WAIT_TIMEOUT) {
            Fire();
        }
        return 0;
    }

    void Fire() {
        const std::wstring path = ConfigPath();
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
            if (lastWrite_ != 0) {
                lastWrite_ = 0;
                Notify(DefaultConfig());
            }
            return;
        }
        const ULONGLONG stamp =
            (static_cast<ULONGLONG>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
            fad.ftLastWriteTime.dwLowDateTime;
        if (stamp == lastWrite_) return;
        lastWrite_ = stamp;
        Notify(LoadConfig());
    }

    void Notify(const RuntimeConfig& cfg) {
        if (cb_) cb_(ctx_, cfg);
    }

    Callback  cb_ = nullptr;
    void*     ctx_ = nullptr;
    HANDLE    stop_ = nullptr;
    HANDLE    thread_ = nullptr;
    ULONGLONG lastWrite_ = 0;
};

// 进程级共享配置：audiodg 里所有 APO 实例共用一份配置和一条监视线程
class GlobalConfig {
public:
    static GlobalConfig& Get() {
        static GlobalConfig instance;
        return instance;
    }

    void EnsureWatching() {
        if (InterlockedCompareExchange(&started_, 1, 0) == 0) {
            watcher_.Start(&GlobalConfig::OnChange, this);
        }
    }

    // 拷贝一份当前配置（非实时线程用）
    RuntimeConfig Snapshot() {
        RuntimeConfig c;
        AcquireSRWLockShared(&lock_);
        c = cfg_;
        ReleaseSRWLockShared(&lock_);
        return c;
    }

    // 版本号：实时线程只用它判断"要不要重建系数"
    LONG64 Generation() {
        return InterlockedCompareExchange64(&generation_, 0, 0);
    }

private:
    GlobalConfig() {
        InitializeSRWLock(&lock_);
        cfg_ = DefaultConfig();
        generation_ = 1;
    }

    static void OnChange(void* ctx, const RuntimeConfig& c) {
        GlobalConfig* self = static_cast<GlobalConfig*>(ctx);
        AcquireSRWLockExclusive(&self->lock_);
        self->cfg_ = c;
        ReleaseSRWLockExclusive(&self->lock_);
        InterlockedIncrement64(&self->generation_);
    }

    SRWLOCK       lock_;
    RuntimeConfig cfg_;
    volatile LONG64 generation_;
    volatile LONG started_ = 0;
    ConfigWatcher watcher_;
};

}  // namespace shengsound
