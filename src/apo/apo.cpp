// ShengSound APO —— 系统级均衡器（Audio Processing Object）
//
// 运行位置：audiodg.exe（音频引擎的用户态进程），对所有走这个音频端点的
// 应用生效，不改动 QcomAudio 驱动本身。
//
// 注册方式见 installer/Install-ShengSound.ps1：
//   * HKLM\SOFTWARE\Classes\CLSID\{本 APO 的 CLSID}\InProcServer32 -> 本 DLL
//   * 端点 HKLM\SOFTWARE\Microsoft\...\MMDevices\Audio\Render\{端点}\FxProperties
//       {d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5  (SFX)
//       {d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7  (EFX)  —— 由脚本按模式二选一
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <audioenginebaseapo.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <new>

#include "eq_engine.h"
#include "presets.h"
#include "config.h"

// ---------------------------------------------------------------------------
// 标识
// ---------------------------------------------------------------------------

static const CLSID CLSID_ShengSoundApo =
    {0x7c3f9b21, 0x4d5e, 0x4f6a, {0x9b, 0x21, 0x5c, 0x7e, 0x11, 0x3a, 0x44, 0x01}};

static const wchar_t kWszFriendlyName[] = L"ShengSound 均衡器 APO";
static const wchar_t kWszApoDll[]       = L"ShengSoundApo.dll";

static HINSTANCE g_hModule = nullptr;

namespace shengsound {

constexpr UINT32 kMaxChunkFrames = 512;

// KSDATAFORMAT_SUBTYPE_PCM / IEEE_FLOAT（自带一份，避免依赖 ksguid.lib）
const GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010,
                          {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
const GUID kSubtypeIeeeFloat = {0x00000003, 0x0000, 0x0010,
                                {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

struct StreamFormat {
    int  channels = 2;
    int  rate     = 48000;
    int  bits     = 16;
    bool isFloat  = false;
};

bool GetStreamFormat(IAudioMediaType* mt, StreamFormat* out) {
    if (!mt || !out) return false;
    // IAudioMediaType::GetAudioFormat() 返回 const WAVEFORMATEX*
    const WAVEFORMATEX* wfx = mt->GetAudioFormat();
    if (!wfx) return false;

    bool isFloat = false;
    if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        isFloat = true;
    } else if (wfx->wFormatTag == WAVE_FORMAT_PCM) {
        isFloat = false;
    } else if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const WAVEFORMATEXTENSIBLE* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
        if (IsEqualGUID(ext->SubFormat, kSubtypeIeeeFloat)) {
            isFloat = true;
        } else if (IsEqualGUID(ext->SubFormat, kSubtypePcm)) {
            isFloat = false;
        } else {
            return false;
        }
    } else {
        return false;
    }

    if (wfx->nChannels < 1 || wfx->nChannels > kMaxChannels) return false;
    if (wfx->nSamplesPerSec < 8000 || wfx->nSamplesPerSec > 384000) return false;
    if (isFloat && wfx->wBitsPerSample != 32) return false;
    if (!isFloat && wfx->wBitsPerSample != 16) return false;

    out->channels = static_cast<int>(wfx->nChannels);
    out->rate     = static_cast<int>(wfx->nSamplesPerSec);
    out->bits     = static_cast<int>(wfx->wBitsPerSample);
    out->isFloat  = isFloat;
    return true;
}

bool IsSupportedFormat(IAudioMediaType* mt) {
    StreamFormat f;
    return GetStreamFormat(mt, &f);
}

}  // namespace shengsound

using namespace shengsound;

// ---------------------------------------------------------------------------
// APO 实现
// ---------------------------------------------------------------------------

class CShengSoundApo final : public IAudioProcessingObject,
                             public IAudioProcessingObjectRT,
                             public IAudioProcessingObjectConfiguration,
                             public IAudioSystemEffects2 {
public:
    CShengSoundApo() : ref_(1) {
        InitializeSRWLock(&stateLock_);
    }

    // ---- IUnknown ----
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IAudioProcessingObject))) {
            *ppv = static_cast<IAudioProcessingObject*>(this);
        } else if (IsEqualIID(riid, __uuidof(IAudioProcessingObjectRT))) {
            *ppv = static_cast<IAudioProcessingObjectRT*>(this);
        } else if (IsEqualIID(riid, __uuidof(IAudioProcessingObjectConfiguration))) {
            *ppv = static_cast<IAudioProcessingObjectConfiguration*>(this);
        } else if (IsEqualIID(riid, __uuidof(IAudioSystemEffects))) {
            *ppv = static_cast<IAudioSystemEffects*>(this);        } else if (IsEqualIID(riid, __uuidof(IAudioSystemEffects2))) {
            *ppv = static_cast<IAudioSystemEffects2*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    // ---- IAudioProcessingObject ----
    HRESULT STDMETHODCALLTYPE GetLatency(HNSTIME* pTime) override {
        if (!pTime) return E_POINTER;
        *pTime = 0;  // 限制器无前瞻，不引入额外延迟
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        AcquireSRWLockExclusive(&stateLock_);
        proc_.Reset();
        if (locked_) {
            proc_.SetChain(chain_, static_cast<double>(format_.rate));
        }
        ReleaseSRWLockExclusive(&stateLock_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRegistrationProperties(APO_REG_PROPERTIES** ppRegProp) override {
        if (!ppRegProp) return E_POINTER;
        *ppRegProp = nullptr;

        const UINT32 kNumInterfaces = 5;
        const SIZE_T bytes = sizeof(APO_REG_PROPERTIES) + (kNumInterfaces - 1) * sizeof(IID);
        APO_REG_PROPERTIES* p =
            static_cast<APO_REG_PROPERTIES*>(CoTaskMemAlloc(bytes));
        if (!p) return E_OUTOFMEMORY;
        ZeroMemory(p, bytes);

        p->clsid = CLSID_ShengSoundApo;
        p->Flags = static_cast<APO_FLAG>(APO_FLAG_INPLACE |
                                         APO_FLAG_FRAMESPERSECOND_MUST_MATCH |
                                         APO_FLAG_BITSPERSAMPLE_MUST_MATCH);
        wcscpy_s(p->szFriendlyName, L"ShengSound 均衡器");
        wcscpy_s(p->szCopyrightInfo, L"MIT License");
        p->u32MajorVersion = 1;
        p->u32MinorVersion = 0;
        p->u32MinInputConnections = 1;
        p->u32MaxInputConnections = 1;
        p->u32MinOutputConnections = 1;
        p->u32MaxOutputConnections = 1;
        p->u32MaxInstances = 0xFFFFFFFF;
        p->u32NumAPOInterfaces = kNumInterfaces;
        p->iidAPOInterfaceList[0] = __uuidof(IAudioProcessingObject);
        p->iidAPOInterfaceList[1] = __uuidof(IAudioProcessingObjectRT);
        p->iidAPOInterfaceList[2] = __uuidof(IAudioProcessingObjectConfiguration);
        p->iidAPOInterfaceList[3] = __uuidof(IAudioSystemEffects);
        p->iidAPOInterfaceList[4] = __uuidof(IAudioSystemEffects2);

        *ppRegProp = p;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsInputFormatSupported(IAudioMediaType* pOutputFormat,
                                                     IAudioMediaType* pRequestedInputFormat,
                                                     IAudioMediaType** ppSupportedInputFormat) override {
        UNREFERENCED_PARAMETER(pOutputFormat);
        if (!pRequestedInputFormat) return E_POINTER;
        if (!IsSupportedFormat(pRequestedInputFormat)) return APOERR_FORMAT_NOT_SUPPORTED;
        if (ppSupportedInputFormat) {
            pRequestedInputFormat->AddRef();
            *ppSupportedInputFormat = pRequestedInputFormat;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(IAudioMediaType* pInputFormat,
                                                      IAudioMediaType* pRequestedOutputFormat,
                                                      IAudioMediaType** ppSupportedOutputFormat) override {
        UNREFERENCED_PARAMETER(pInputFormat);
        if (!pRequestedOutputFormat) return E_POINTER;
        if (!IsSupportedFormat(pRequestedOutputFormat)) return APOERR_FORMAT_NOT_SUPPORTED;
        if (ppSupportedOutputFormat) {
            pRequestedOutputFormat->AddRef();
            *ppSupportedOutputFormat = pRequestedOutputFormat;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetInputChannelCount(UINT32* pu32ChannelCount) override {
        if (!pu32ChannelCount) return E_POINTER;
        AcquireSRWLockShared(&stateLock_);
        *pu32ChannelCount = static_cast<UINT32>(format_.channels);
        ReleaseSRWLockShared(&stateLock_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Initialize(UINT32 cbDataSize, BYTE* pbyData) override {
        UNREFERENCED_PARAMETER(cbDataSize);
        UNREFERENCED_PARAMETER(pbyData);
        GlobalConfig::Get().EnsureWatching();
        AcquireSRWLockExclusive(&stateLock_);
        lastGeneration_ = GlobalConfig::Get().Generation();
        cfg_ = GlobalConfig::Get().Snapshot();
        ReleaseSRWLockExclusive(&stateLock_);
        return S_OK;
    }

    // ---- IAudioSystemEffects / 2 ----
    HRESULT STDMETHODCALLTYPE GetEffectsList(GUID** ppEffectsIds, UINT32* pcEffects,
                                             HANDLE hEvent) override {
        UNREFERENCED_PARAMETER(hEvent);
        if (!ppEffectsIds || !pcEffects) return E_POINTER;
        *ppEffectsIds = nullptr;
        *pcEffects = 0;
        return S_OK;
    }

    // ---- IAudioProcessingObjectConfiguration ----
    HRESULT STDMETHODCALLTYPE LockForProcess(UINT32 u32NumInputConnections,
                                             APO_CONNECTION_DESCRIPTOR** ppInputConnections,
                                             UINT32 u32NumOutputConnections,
                                             APO_CONNECTION_DESCRIPTOR** ppOutputConnections) override {
        UNREFERENCED_PARAMETER(ppOutputConnections);
        if (u32NumInputConnections != 1 || u32NumOutputConnections != 1) return E_INVALIDARG;
        if (!ppInputConnections || !ppInputConnections[0]) return E_POINTER;

        StreamFormat f;
        if (!GetStreamFormat(ppInputConnections[0]->pFormat, &f)) {
            return APOERR_FORMAT_NOT_SUPPORTED;
        }

        AcquireSRWLockExclusive(&stateLock_);
        format_ = f;
        framesMax_ = ppInputConnections[0]->u32MaxFrameCount;
        cfg_ = GlobalConfig::Get().Snapshot();
        lastGeneration_ = GlobalConfig::Get().Generation();
        RebuildChainLocked();
        locked_ = true;
        ReleaseSRWLockExclusive(&stateLock_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UnlockForProcess() override {
        AcquireSRWLockExclusive(&stateLock_);
        locked_ = false;
        ReleaseSRWLockExclusive(&stateLock_);
        return S_OK;
    }

    // ---- IAudioProcessingObjectRT ----
    void STDMETHODCALLTYPE APOProcess(UINT32 u32NumInputConnections,
                                      APO_CONNECTION_PROPERTY** ppInputConnections,
                                      UINT32 u32NumOutputConnections,
                                      APO_CONNECTION_PROPERTY** ppOutputConnections) override {
        if (u32NumInputConnections != 1 || u32NumOutputConnections != 1) return;
        if (!ppInputConnections || !ppOutputConnections) return;

        APO_CONNECTION_PROPERTY* in  = ppInputConnections[0];
        APO_CONNECTION_PROPERTY* out = ppOutputConnections[0];
        if (!in || !out || !out->pBuffer) return;

        const UINT32 frames = out->u32ValidFrameCount;
        const int channels  = format_.channels;
        if (frames == 0 || channels <= 0) return;

        BYTE* inBuf  = reinterpret_cast<BYTE*>(in->pBuffer);
        BYTE* outBuf = reinterpret_cast<BYTE*>(out->pBuffer);

        if (in->u32BufferFlags == BUFFER_SILENT) {
            out->u32BufferFlags = BUFFER_SILENT;
            return;
        }
        out->u32BufferFlags = BUFFER_VALID;

        // 配置变了？重建系数（每次交互才发生一次，开销可忽略）
        const LONG64 gen = GlobalConfig::Get().Generation();
        if (gen != lastGeneration_) {
            cfg_ = GlobalConfig::Get().Snapshot();
            lastGeneration_ = gen;
            RebuildChainLocked();
        }

        if (format_.isFloat) {
            float* dst = reinterpret_cast<float*>(outBuf);
            if (inBuf != outBuf) {
                memcpy(dst, inBuf, static_cast<size_t>(frames) * channels * sizeof(float));
            }
            for (UINT32 done = 0; done < frames; done += kMaxChunkFrames) {
                const UINT32 n = (frames - done < kMaxChunkFrames) ? (frames - done) : kMaxChunkFrames;
                proc_.Process(dst + static_cast<size_t>(done) * channels, channels,
                              static_cast<int>(n));
            }
        } else {
            // 16-bit PCM：分块转 float -> 处理 -> 转回
            const INT16* src = reinterpret_cast<const INT16*>(inBuf);
            INT16* dst = reinterpret_cast<INT16*>(outBuf);
            float tmp[kMaxChunkFrames * kMaxChannels];
            for (UINT32 done = 0; done < frames; done += kMaxChunkFrames) {
                const UINT32 n = (frames - done < kMaxChunkFrames) ? (frames - done) : kMaxChunkFrames;
                const size_t samples = static_cast<size_t>(n) * channels;
                const INT16* s = src + static_cast<size_t>(done) * channels;
                for (size_t i = 0; i < samples; ++i) {
                    tmp[i] = static_cast<float>(s[i]) * (1.0f / 32768.0f);
                }
                proc_.Process(tmp, channels, static_cast<int>(n));
                INT16* d = dst + static_cast<size_t>(done) * channels;
                for (size_t i = 0; i < samples; ++i) {
                    float v = tmp[i] * 32768.0f;
                    if (v > 32767.0f) v = 32767.0f;
                    if (v < -32768.0f) v = -32768.0f;
                    d[i] = static_cast<INT16>(v);
                }
            }
        }
    }

    UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32 u32OutputFrameCount) override {
        return u32OutputFrameCount;
    }

    UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32 u32InputFrameCount) override {
        return u32InputFrameCount;
    }

private:
    void RebuildChainLocked() {
        chain_ = BuildChain(static_cast<double>(format_.rate), cfg_.params);
        proc_.SetChain(chain_, static_cast<double>(format_.rate));
    }

    LONG                       ref_;
    SRWLOCK                    stateLock_;
    shengsound::EqProcessor    proc_;
    shengsound::Chain          chain_;
    shengsound::RuntimeConfig  cfg_;
    shengsound::StreamFormat   format_;
    LONG64                     lastGeneration_ = 0;
    UINT32                     framesMax_ = 0;
    bool                       locked_ = false;
};

// ---------------------------------------------------------------------------
// 类工厂 + 导出
// ---------------------------------------------------------------------------

class CShengSoundApoFactory final : public IClassFactory {
public:
    CShengSoundApoFactory() : ref_(1) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IClassFactory))) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&ref_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid,
                                             void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        if (!ppv) return E_POINTER;
        CShengSoundApo* apo = new (std::nothrow) CShengSoundApo();
        if (!apo) return E_OUTOFMEMORY;
        const HRESULT hr = apo->QueryInterface(riid, ppv);
        apo->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }

private:
    LONG ref_;
};

static HRESULT WriteRegString(HKEY root, const wchar_t* sub, const wchar_t* name,
                              const wchar_t* value) {
    HKEY key = nullptr;
    LONG st = RegCreateKeyExW(root, sub, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS) return HRESULT_FROM_WIN32(st);
    st = RegSetValueExW(key, name, 0, REG_SZ,
                        reinterpret_cast<const BYTE*>(value),
                        static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(st);
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, CLSID_ShengSoundApo)) return CLASS_E_CLASSNOTAVAILABLE;

    CShengSoundApoFactory* factory = new (std::nothrow) CShengSoundApoFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return S_FALSE;  // audiodg 生命周期内常驻，简单可靠
}

STDAPI DllRegisterServer() {
    wchar_t dllPath[MAX_PATH] = {};
    if (!GetModuleFileNameW(g_hModule, dllPath, MAX_PATH)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    wchar_t clsidKey[128] = {};
    StringFromGUID2(CLSID_ShengSoundApo, clsidKey, 128);  // 形如 {7C3F9B21-...}

    wchar_t sub[512] = {};
    swprintf_s(sub, L"SOFTWARE\\Classes\\CLSID\\%s", clsidKey);
    HRESULT hr = WriteRegString(HKEY_LOCAL_MACHINE, sub, nullptr, kWszFriendlyName);
    if (FAILED(hr)) return hr;

    swprintf_s(sub, L"SOFTWARE\\Classes\\CLSID\\%s\\InProcServer32", clsidKey);
    hr = WriteRegString(HKEY_LOCAL_MACHINE, sub, nullptr, dllPath);
    if (FAILED(hr)) return hr;
    return WriteRegString(HKEY_LOCAL_MACHINE, sub, L"ThreadingModel", L"Both");
}

STDAPI DllUnregisterServer() {
    wchar_t clsidKey[128] = {};
    StringFromGUID2(CLSID_ShengSoundApo, clsidKey, 128);
    wchar_t sub[512] = {};
    swprintf_s(sub, L"SOFTWARE\\Classes\\CLSID\\%s", clsidKey);
    const LONG st = RegDeleteTreeW(HKEY_LOCAL_MACHINE, sub);
    if (st == ERROR_FILE_NOT_FOUND) return S_OK;
    return HRESULT_FROM_WIN32(st);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    UNREFERENCED_PARAMETER(reserved);
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
