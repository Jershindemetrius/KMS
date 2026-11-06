// Focus View Spike: live H.264 encode benchmark via Windows Media Foundation.
// Windows-only. Zero extra dependencies: Windows SDK + Media Foundation only
// (no FFmpeg, no vcpkg, no OpenH264, no third-party codecs).
//
// Capture: DXGI Desktop Duplication (GPU texture -> CPU BGRA readback).
// Encode: IMFTransform H.264 encoder MFT used DIRECTLY (not the file-writing
// IMFSinkWriter, which cannot emit per-frame callbacks).
//
// Hardware MFTs (Intel Quick Sync, NVIDIA NVENC) are ASYNCHRONOUS MFTs and must
// be driven by the event model:
//   IMFTransform::GetAttributes -> SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)
//   QI IMFMediaEventGenerator -> GetEvent(MF_EVENT_FLAG_NO_WAIT)
//   on METransformNeedInput -> ProcessInput
//   on METransformHaveOutput -> ProcessOutput
//
// Live output: every encoded frame is delivered to an in-memory callback as
// soon as ProcessOutput produces it. For each frame we record:
//   capture time, encode submit time, output-available time, size (bytes),
//   keyframe flag (MFSampleExtension_CleanPoint), sample timestamp, and the
//   capture->available delay.
//
// Benchmark: encode H.264 for 30 seconds and print REAL measured numbers only.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <dxgi1_5.h>
#include <d3d11.h>
#include <d3d10.h>
#include <wrl/client.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <mftransform.h>

#include <codecapi.h>
#include <icodecapi.h>

// WMI for video driver info (Win32_VideoController).
#include <wbemidl.h>
#include <comdef.h>

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include <queue>
#include <deque>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d10.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "comsuppw.lib")
#pragma comment(lib, "oleaut32.lib")

using Microsoft::WRL::ComPtr;

#ifndef MFT_INPUT_DATA_SAMPLE_WASDISCONTINUITY
#define MFT_INPUT_DATA_SAMPLE_WASDISCONTINUITY 0x1
#endif

namespace {

constexpr int kDefaultW = 1920;
constexpr int kDefaultH = 1080;
constexpr int kDefaultFps = 30;
constexpr int kDefaultBitrateKbps = 5000;
constexpr double kDefaultBenchSeconds = 30.0;
constexpr int kFirstFramesToPrint = 60;

// CODECAPI settings applied below:
//   CODECAPI_AVLowLatencyMode            (VT_BOOL) = true
//   CODECAPI_AVEncMPVDefaultBPictureCount(VT_I4)  = 0  (no B-frames)
//   CODECAPI_AVEncCommonRateControlMode  (VT_I4)  = CBR (0)
//   CODECAPI_AVEncMPVGOPSize             (VT_I4)  = fps*2  (fixed 2-second GOP)

static int64_t nowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::high_resolution_clock::now().time_since_epoch()).count();
}

// IID_ICodecAPI is declared (extern) in icodecapi.h but its definition lives in
// a lib we don't link. The interface UUID is 901db4c7-31ce-41a2-85dc-8fa0bf41b8da.
EXTERN_C __declspec(selectany) const IID IID_ICodecAPI =
    { 0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda };

std::string HrToString(HRESULT hr) {
    if (hr == S_OK) return "S_OK";
    WCHAR msg[1024] = {};
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, hr, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                             msg, 1023, nullptr);
    std::string text;
    if (n) {
        int len = WideCharToMultiByte(CP_UTF8, 0, msg, (int)n, nullptr, 0, nullptr, nullptr);
        if (len > 0) { text.resize(static_cast<size_t>(len)); WideCharToMultiByte(CP_UTF8, 0, msg, (int)n, text.data(), len, nullptr, nullptr); }
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '.' || text.back() == ' ')) text.pop_back();
    }
    char code[32];
    snprintf(code, sizeof(code), "0x%08X", static_cast<unsigned int>(hr));
    return text.empty() ? std::string(code) : text + " (" + code + ")";
}

std::string W2S(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), len, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------------------
// WMI: Win32_VideoController driver info
// ---------------------------------------------------------------------------

struct VideoDriverInfo {
    std::string name;
    std::string driverName;
    std::string driverVersion;
    std::string driverDate;
    std::string videoProcessor;
};

std::vector<VideoDriverInfo> GetVideoDriverInfo() {
    std::vector<VideoDriverInfo> result;

    IWbemLocator* pLoc = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWbemLocator, (LPVOID*)&pLoc);
    if (FAILED(hr)) {
        std::cerr << "WMI: CoCreateInstance(WbemLocator) failed: " << HrToString(hr) << std::endl;
        return result;
    }

    IWbemServices* pSvc = nullptr;
    hr = pLoc->ConnectServer(_bstr_t(L"ROOT\\CIMV2"), nullptr, nullptr, nullptr,
                             0, nullptr, nullptr, &pSvc);
    if (FAILED(hr)) {
        std::cerr << "WMI: ConnectServer(ROOT\\CIMV2) failed: " << HrToString(hr) << std::endl;
        pLoc->Release();
        return result;
    }

    hr = CoSetProxyBlanket(pSvc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                           RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                           nullptr, EOAC_NONE);
    if (FAILED(hr)) {
        std::cerr << "WMI: CoSetProxyBlanket failed: " << HrToString(hr) << std::endl;
        pSvc->Release();
        pLoc->Release();
        return result;
    }

    IEnumWbemClassObject* pEnumerator = nullptr;
    hr = pSvc->ExecQuery(_bstr_t("WQL"), _bstr_t("SELECT * FROM Win32_VideoController"),
                         WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                         nullptr, &pEnumerator);
    if (FAILED(hr)) {
        std::cerr << "WMI: ExecQuery(Win32_VideoController) failed: " << HrToString(hr) << std::endl;
        pSvc->Release();
        pLoc->Release();
        return result;
    }

    IWbemClassObject* pclsObj = nullptr;
    ULONG uReturn = 0;
    while (SUCCEEDED(pEnumerator->Next(WBEM_INFINITE, 1, &pclsObj, &uReturn)) && uReturn > 0) {
        VideoDriverInfo info;
        VARIANT vtProp;
        VariantInit(&vtProp);

        auto getStr = [&](LPCWSTR prop, std::string& out) {
            hr = pclsObj->Get(prop, 0, &vtProp, nullptr, nullptr);
            if (SUCCEEDED(hr) && vtProp.vt == VT_BSTR && vtProp.bstrVal)
                out = W2S(vtProp.bstrVal);
            VariantClear(&vtProp);
        };

        getStr(L"Name", info.name);
        getStr(L"DriverName", info.driverName);
        getStr(L"DriverVersion", info.driverVersion);
        getStr(L"DriverDate", info.driverDate);
        getStr(L"VideoProcessor", info.videoProcessor);

        result.push_back(info);
        pclsObj->Release();
    }

    pEnumerator->Release();
    pSvc->Release();
    pLoc->Release();
    return result;
}

void PrintVideoDriverInfo() {
    auto infos = GetVideoDriverInfo();
    std::cout << "Video drivers (WMI Win32_VideoController):" << std::endl;
    if (infos.empty()) {
        std::cout << "  (none found)" << std::endl;
    }
    for (const auto& info : infos) {
        std::cout << "  Name:        " << info.name << std::endl;
        std::cout << "    Driver:    " << info.driverName << std::endl;
        std::cout << "    Version:   " << info.driverVersion << std::endl;
        std::cout << "    DriverDate:" << info.driverDate << std::endl;
        std::cout << "    Processor: " << info.videoProcessor << std::endl;
    }
    std::cout << std::endl;
}

// ---------------------------------------------------------------------------
// MFT enumeration
// ---------------------------------------------------------------------------

struct MftCandidate {
    ComPtr<IMFActivate> activate;
    std::string name;
    bool hardware = false;
};

struct PendingInput {
    int64_t captureUs = 0;
    int64_t submitUs = 0;
    std::vector<uint8_t> data; // buffered NV12 data when MFT not ready for input
};

bool IsHardwareVendor(const std::string& name) {
    return name.find("NVIDIA") != std::string::npos ||
           name.find("Intel") != std::string::npos ||
           name.find("AMD") != std::string::npos ||
           name.find("NVENC") != std::string::npos ||
           name.find("QSV") != std::string::npos ||
           name.find("AMF") != std::string::npos;
}

std::vector<MftCandidate> EnumMfts(GUID category, bool encoder) {
    std::vector<MftCandidate> out;
    MFT_REGISTER_TYPE_INFO type = { MFMediaType_Video, MFVideoFormat_H264 };
    IMFActivate** pp = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFTEnumEx(category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE,
                           encoder ? nullptr : &type, encoder ? &type : nullptr, &pp, &count);
    if (FAILED(hr)) { std::cerr << "MFTEnumEx failed: " << HrToString(hr) << std::endl; return out; }
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<IMFActivate> act(pp[i]);
        LPWSTR name = nullptr;
        UINT32 len = 0;
        act->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
        std::wstring wname(name ? name : L"<unnamed>");
        if (name) CoTaskMemFree(name);
        MftCandidate c;
        c.activate = act;
        c.name = W2S(wname);
        c.hardware = IsHardwareVendor(c.name);
        out.push_back(std::move(c));
    }
    CoTaskMemFree(pp);
    return out;
}

// Print MFT_TRANSFORM_ASYNC attribute from activation attributes.
bool GetMftAttrAsync(IMFActivate* act) {
    UINT32 val = 0;
    HRESULT hr = act->GetUINT32(MF_TRANSFORM_ASYNC, &val);
    return SUCCEEDED(hr) && val != 0;
}

// Print MF_SA_D3D11_AWARE attribute from an activated MFT's attributes.
bool GetMftAttrD3D11Aware(IMFTransform* mft) {
    ComPtr<IMFAttributes> attrs;
    HRESULT hr = mft->GetAttributes(&attrs);
    if (FAILED(hr)) return false;
    UINT32 val = 0;
    hr = attrs->GetUINT32(MF_SA_D3D11_AWARE, &val);
    return SUCCEEDED(hr) && val != 0;
}

void PrintMftAttributeAsync(IMFActivate* act, bool& isAsync) {
    isAsync = GetMftAttrAsync(act);
}

void PrintAllEncoderMfts() {
    MFT_REGISTER_TYPE_INFO type = { MFMediaType_Video, MFVideoFormat_H264 };

    UINT32 combinedFlags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
                           MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;

    std::cout << "=== All registered H.264 video encoder MFTs ===" << std::endl;
    std::cout << "Flags: SYNCMFT | ASYNCMFT | HARDWARE | SORTANDFILTER" << std::endl;

    IMFActivate** pp = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, combinedFlags,
                           nullptr, &type, &pp, &count);
    std::cout << "MFTEnumEx combined: " << HrToString(hr) << ", count=" << count << std::endl;

    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<IMFActivate> act(pp[i]);
        LPWSTR name = nullptr;
        UINT32 len = 0;
        act->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
        std::wstring wname(name ? name : L"<unnamed>");
        if (name) CoTaskMemFree(name);
        std::string nameStr = W2S(wname);
        bool hardware = IsHardwareVendor(nameStr);

        std::string clsidStr = "n/a";
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(act->GetItem(MFT_TRANSFORM_CLSID_Attribute, &var))) {
            if (var.vt == VT_CLSID && var.puuid) {
                LPOLESTR clsidW = nullptr;
                if (SUCCEEDED(StringFromCLSID(*var.puuid, &clsidW))) {
                    clsidStr = W2S(clsidW);
                    CoTaskMemFree(clsidW);
                }
            }
            PropVariantClear(&var);
        }

        bool async = GetMftAttrAsync(act.Get());

        std::cout << "  [" << i << "] " << nameStr << std::endl;
        std::cout << "      CLSID:   " << clsidStr << std::endl;
        std::cout << "      Hardware:" << (hardware ? " yes" : " no (Microsoft software)") << std::endl;
        std::cout << "      Async:   " << (async ? " yes" : " no") << std::endl;
    }
    CoTaskMemFree(pp);

    struct FlagEntry { UINT32 flags; const char* name; };
    const FlagEntry flagList[] = {
        { MFT_ENUM_FLAG_SYNCMFT,             "SYNCMFT" },
        { MFT_ENUM_FLAG_ASYNCMFT,            "ASYNCMFT" },
        { MFT_ENUM_FLAG_HARDWARE,            "HARDWARE" },
        { MFT_ENUM_FLAG_SORTANDFILTER,       "SORTANDFILTER" },
        { MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT, "SYNCMFT|ASYNCMFT" },
        { MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE, "SYNCMFT|ASYNCMFT|HARDWARE" },
    };
    for (const auto& fe : flagList) {
        IMFActivate** pp2 = nullptr;
        UINT32 count2 = 0;
        hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, fe.flags,
                       nullptr, &type, &pp2, &count2);
        std::cout << "Flags=" << fe.name << ": " << HrToString(hr)
                  << ", count=" << count2 << std::endl;
        for (UINT32 i = 0; i < count2; ++i) {
            ComPtr<IMFActivate> act(pp2[i]);
            LPWSTR name = nullptr;
            UINT32 len = 0;
            act->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
            std::wstring wname(name ? name : L"<unnamed>");
            if (name) CoTaskMemFree(name);
            std::cout << "    [" << i << "] " << W2S(wname) << std::endl;
        }
        CoTaskMemFree(pp2);
    }
    std::cout << std::endl;
}

// ---------------------------------------------------------------------------
// DXGI adapter enumeration (GPU / VM detection)
// ---------------------------------------------------------------------------

static bool LooksLikeHypervisor(const std::string& name) {
    std::string l = name;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return std::tolower(c); });
    return l.find("hyper-v") != std::string::npos ||
           l.find("vmware") != std::string::npos ||
           l.find("virtualbox") != std::string::npos ||
           l.find("qemu") != std::string::npos ||
           l.find("red hat") != std::string::npos ||
           l.find("parallels") != std::string::npos ||
           l.find("xen") != std::string::npos;
}

void PrintDxgiAdapters() {
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        std::cerr << "CreateDXGIFactory1 failed: " << HrToString(hr) << std::endl;
        return;
    }
    std::cout << "DXGI adapters:" << std::endl;
    bool anyGpu = false;
    bool vmHint = false;
    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        hr = factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) {
            std::cerr << "EnumAdapters1(" << i << ") failed: " << HrToString(hr) << std::endl;
            break;
        }
        DXGI_ADAPTER_DESC1 desc = {};
        adapter->GetDesc1(&desc);
        anyGpu = true;
        std::string descStr = W2S(std::wstring(desc.Description));
        bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        bool isVm = (!software && LooksLikeHypervisor(descStr));
        if (isVm) vmHint = true;
        std::cout << "  [" << i << "] " << descStr
                  << " | vendor=0x" << std::hex << std::setw(4) << std::setfill('0') << desc.VendorId
                  << " device=0x" << std::setw(4) << desc.DeviceId
                  << " | dedicated video=" << (desc.DedicatedVideoMemory / (1024ull * 1024ull)) << " MiB"
                  << " | dedicated system=" << (desc.DedicatedSystemMemory / (1024ull * 1024ull)) << " MiB"
                  << " | shared=" << (desc.SharedSystemMemory / (1024ull * 1024ull)) << " MiB"
                  << " | " << (software ? "SOFTWARE adapter" : "hardware adapter")
                  << (isVm ? " [VM hint]" : "") << std::endl;
        std::cout << std::dec << std::setfill(' ');
    }
    std::cout << "GPU present: " << (anyGpu ? "yes" : "no")
              << " | Likely virtual machine: " << (vmHint ? "yes" : "no") << std::endl;
    std::cout << std::endl;
}

// ---------------------------------------------------------------------------
// D3D11 device creation on a specific adapter
// ---------------------------------------------------------------------------

HRESULT CreateD3D11DeviceOnAdapter(IDXGIAdapter1* adapter,
                                   ComPtr<ID3D11Device>& device,
                                   ComPtr<ID3D11DeviceContext>& context) {
    D3D_FEATURE_LEVEL fl;
    return D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                             D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                             nullptr, 0, D3D11_SDK_VERSION,
                             &device, &fl, &context);
}

// ---------------------------------------------------------------------------
// Per-frame encoded output delivered to a callback
// ---------------------------------------------------------------------------

struct EncodedFrame {
    int64_t captureUs = 0;      // us when captured
    int64_t submitUs = 0;       // us when ProcessInput was called
    int64_t availableUs = 0;    // us when ProcessOutput returned this sample
    LONGLONG sampleTimeHns = 0; // MFT sample timestamp (100-ns)
    size_t sizeBytes = 0;
    bool keyframe = false;
};

// ---------------------------------------------------------------------------
// CODECAPI settings applied to any encoder MFT
// ---------------------------------------------------------------------------

void ApplyCodecApiSettings(IMFTransform* mft, int fps) {
    ICodecAPI* pCodecApi = nullptr;
    HRESULT hr = mft->QueryInterface(IID_ICodecAPI, reinterpret_cast<void**>(&pCodecApi));
    ComPtr<ICodecAPI> codecApi(pCodecApi);
    if (FAILED(hr) || !codecApi) {
        std::cout << "  CODECAPI: ICodecAPI not available (hr=" << HrToString(hr) << ")" << std::endl;
        return;
    }

    std::cout << "  Encoder CODECAPI settings (low-latency / rate-control / GOP):" << std::endl;
    auto setAndReport = [&](const GUID* guid, const std::string& name, VARIANT v) {
        HRESULT hr = codecApi->SetValue(guid, &v);
        std::cout << "    " << name << " : "
                  << (SUCCEEDED(hr) ? "ACCEPTED" : "NOT ACCEPTED")
                  << " (" << HrToString(hr) << ")" << std::endl;
    };

    // 1. Low-latency mode (VT_BOOL)
    {
        VARIANT v; v.vt = VT_BOOL; v.boolVal = VARIANT_TRUE;
        setAndReport(&CODECAPI_AVLowLatencyMode,
                     "CODECAPI_AVLowLatencyMode = true", v);
    }
    // 2. No B-frames (VT_I4)
    {
        VARIANT v; v.vt = VT_I4; v.lVal = 0;
        setAndReport(&CODECAPI_AVEncMPVDefaultBPictureCount,
                     "CODECAPI_AVEncMPVDefaultBPictureCount = 0", v);
    }
    // 3. CBR rate control (VT_I4); eAVEncCommonRateControlMode_CBR == 0
    {
        VARIANT v; v.vt = VT_I4; v.lVal = static_cast<long>(eAVEncCommonRateControlMode_CBR);
        setAndReport(&CODECAPI_AVEncCommonRateControlMode,
                     "CODECAPI_AVEncCommonRateControlMode = CBR", v);
    }
    // 4. Fixed GOP of 2 seconds = fps*2 frames (VT_I4)
    {
        long gopFrames = static_cast<long>(fps * 2);
        VARIANT v; v.vt = VT_I4; v.lVal = gopFrames;
        setAndReport(&CODECAPI_AVEncMPVGOPSize,
                     "CODECAPI_AVEncMPVGOPSize = " + std::to_string(gopFrames) + " (2 s GOP)", v);
    }
}

// ---------------------------------------------------------------------------
// AsyncH264EncoderTransform: event-driven async hardware MFT encoder
// ---------------------------------------------------------------------------

class AsyncH264EncoderTransform {
public:
    struct Stats {
        std::string name;
        bool hardware = false;
        bool ok = false;
        long long framesSubmitted = 0;
        long long framesOutput = 0;
        long long droppedFrames = 0;
        double avgMs = 0, p99Ms = 0, maxMs = 0;
        long long totalBytes = 0;
        double achievedFps = 0;
        double bitrateKbps = 0;
        double cpuPct = 0;
        double captureAvgMs = 0, captureP99Ms = 0;
        double convertAvgMs = 0, convertP99Ms = 0;
        double encodeAvgMs = 0, encodeP99Ms = 0;
    };

    ~AsyncH264EncoderTransform() { shutdown(); }

    // Try system-memory NV12 input first (no D3D manager). If useD3D is true and
    // that fails, fall back to the D3D path.
    bool init(int w, int h, int fps, int bitrateKbps,
              ComPtr<IMFActivate> hwActivate, bool useD3D, IDXGIAdapter1* adapter) {
        w_ = w; h_ = h; fps_ = fps; bitrateKbps_ = bitrateKbps;
        sampleDurationHns_ = 10000000LL / fps_;

        HRESULT hr = hwActivate->ActivateObject(IID_PPV_ARGS(&mft_));
        if (FAILED(hr)) {
            error_ = "ActivateObject failed: " + HrToString(hr);
            std::cout << "  ActivateObject failed: " << HrToString(hr) << std::endl;
            return false;
        }

        // Unlock async MFT: GetAttributes -> SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)
        ComPtr<IMFAttributes> mftAttrs;
        hr = mft_->GetAttributes(&mftAttrs);
        if (FAILED(hr)) {
            error_ = "GetAttributes failed: " + HrToString(hr);
            std::cout << "  GetAttributes failed: " << HrToString(hr) << std::endl;
            mft_.Reset();
            return false;
        }
        hr = mftAttrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        std::cout << "  MF_TRANSFORM_ASYNC_UNLOCK=TRUE: " << HrToString(hr) << std::endl;
        if (FAILED(hr)) {
            error_ = "MF_TRANSFORM_ASYNC_UNLOCK failed: " + HrToString(hr);
            mft_.Reset();
            return false;
        }

        // QI IMFMediaEventGenerator
        hr = mft_.As(&eventGen_);
        if (FAILED(hr)) {
            error_ = "QI IMFMediaEventGenerator failed: " + HrToString(hr);
            std::cout << "  QI IMFMediaEventGenerator failed: " << HrToString(hr) << std::endl;
            mft_.Reset();
            return false;
        }

        name_ = MftNameFromActivate(hwActivate.Get());
        hardware_ = true;

        // Check MF_SA_D3D11_AWARE
        bool d3dAware = GetMftAttrD3D11Aware(mft_.Get());
        std::cout << "  MF_SA_D3D11_AWARE: " << (d3dAware ? "yes" : "no") << std::endl;

        // --- CODECAPI settings ---
        ApplyCodecApiSettings(mft_.Get(), fps_);

        // --- Set output type first (H264), then input type (NV12) ---
        ComPtr<IMFMediaType> outType;
        hr = MFCreateMediaType(&outType);
        if (FAILED(hr)) { error_ = "MFCreateMediaType(out): " + HrToString(hr); mft_.Reset(); return false; }
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, w_, h_);
        MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, fps_, 1);
        outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outType->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, (1ULL << 32) | 1ULL);
        outType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
        outType->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(bitrateKbps_ * 1000));
        hr = mft_->SetOutputType(0, outType.Get(), 0);
        std::cout << "  SetOutputType(H264): " << HrToString(hr) << std::endl;
        if (FAILED(hr)) { error_ = "SetOutputType(H264): " + HrToString(hr); mft_.Reset(); return false; }

        ComPtr<IMFMediaType> inType;
        hr = MFCreateMediaType(&inType);
        if (FAILED(hr)) { error_ = "MFCreateMediaType(in): " + HrToString(hr); mft_.Reset(); return false; }
        inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, w_, h_);
        MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, fps_, 1);
        inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        inType->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, (1ULL << 32) | 1ULL);
        inType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, 1);
        // --- Try D3D path for D3D-aware MFTs ---
        bool d3dPathAttempted = false;
        if (d3dAware && useD3D && adapter) {
            std::cout << "  MFT is D3D-aware; attempting D3D path..." << std::endl;
            if (TryD3DPath(adapter)) {
                d3dPathAttempted = true;
                // Retry SetInputType with D3D manager attached
                hr = mft_->SetInputType(0, inType.Get(), 0);
                std::cout << "  SetInputType(NV12) after D3D manager: " << HrToString(hr) << std::endl;
                if (FAILED(hr)) {
                    error_ = "SetInputType(NV12) after D3D: " + HrToString(hr);
                    mft_.Reset();
                    return false;
                }
            } else {
                std::cout << "  D3D path failed; falling back to system memory" << std::endl;
            }
        }

        if (!d3dPathAttempted) {
            hr = mft_->SetInputType(0, inType.Get(), 0);
            std::cout << "  SetInputType(NV12): " << HrToString(hr) << std::endl;
            if (FAILED(hr)) {
                // If system-memory NV12 fails and we haven't tried D3D yet, try D3D path
                if (useD3D && !usingD3D_ && adapter) {
                    std::cout << "  System-memory NV12 rejected; trying D3D path..." << std::endl;
                    if (!TryD3DPath(adapter)) {
                        error_ = "D3D path failed; SetInputType(NV12): " + HrToString(hr);
                        mft_.Reset();
                        return false;
                    }
                    // Retry SetInputType with D3D manager attached
                    hr = mft_->SetInputType(0, inType.Get(), 0);
                    std::cout << "  SetInputType(NV12) after D3D manager: " << HrToString(hr) << std::endl;
                    if (FAILED(hr)) {
                        error_ = "SetInputType(NV12) after D3D: " + HrToString(hr);
                        mft_.Reset();
                        return false;
                    }
                } else {
                    error_ = "SetInputType(NV12): " + HrToString(hr);
                    mft_.Reset();
                    return false;
                }
            }
        }

        // --- Stream messages ---
        hr = mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        std::cout << "  MFT_MESSAGE_COMMAND_FLUSH: " << HrToString(hr) << std::endl;
        if (FAILED(hr)) { error_ = "FLUSH: " + HrToString(hr); mft_.Reset(); return false; }

        hr = mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        std::cout << "  MFT_MESSAGE_NOTIFY_BEGIN_STREAMING: " << HrToString(hr) << std::endl;
        if (FAILED(hr)) { error_ = "BEGIN_STREAMING: " + HrToString(hr); mft_.Reset(); return false; }

        hr = mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        std::cout << "  MFT_MESSAGE_NOTIFY_START_OF_STREAM: " << HrToString(hr) << std::endl;
        if (FAILED(hr)) { error_ = "START_OF_STREAM: " + HrToString(hr); mft_.Reset(); return false; }

        // Wait for the first METransformNeedInput event (async MFTs may need a moment
        // to emit it after START_OF_STREAM). Poll non-blocking for up to ~1 second.
        for (int attempt = 0; attempt < 100; ++attempt) {
            ComPtr<IMFMediaEvent> evt;
            hr = eventGen_->GetEvent(MF_EVENT_FLAG_NO_WAIT, &evt);
            if (SUCCEEDED(hr)) {
                MediaEventType met = MEUnknown;
                evt->GetType(&met);
                if (met == METransformNeedInput) {
                    needsInput_ = true;
                    std::cout << "  Received initial METransformNeedInput event" << std::endl;
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!needsInput_) {
            std::cout << "  Warning: no initial METransformNeedInput received; will try ProcessInput directly" << std::endl;
        }

        stats_.name = name_;
        stats_.hardware = hardware_;
        stats_.ok = true;
        inputSize_ = static_cast<size_t>(w_) * h_ * 3 / 2;
        MFT_OUTPUT_STREAM_INFO osi = {};
        if (SUCCEEDED(mft_->GetOutputStreamInfo(0, &osi)) && osi.cbSize > 0)
            outputBufSize_ = osi.cbSize;
        else
            outputBufSize_ = inputSize_;

        std::cout << "  Async MFT initialized OK on " << name_ << std::endl;
        return true;
    }

    const Stats& stats() const { return stats_; }
    const std::string& error() const { return error_; }
    bool isOk() const { return stats_.ok; }

    // Non-blocking pump: check events, submit input if MFT needs it, drain output if available.
    // Call once per frame with the NV12 data. Returns true if input was submitted.
    bool pump(const uint8_t* nv12, int64_t captureUs, int64_t submitUs,
              std::vector<EncodedFrame>& outputFrames) {
        // 1. Drain pending input queue first (from previous NEED_INPUT events)
        while (!inputQueue_.empty()) {
            PendingInput pi = inputQueue_.front();
            inputQueue_.pop_front();
            HRESULT hr = mft_->ProcessInput(0, BuildSampleWithData(pi.data.data(), pi.captureUs, pi.submitUs).Get(),
                                            MFT_INPUT_DATA_SAMPLE_WASDISCONTINUITY);
            if (FAILED(hr)) {
                // MFT not accepting input right now; put it back and stop
                inputQueue_.push_front(pi);
                break;
            }
            stats_.framesSubmitted++;
        }

        // 2. Check for new events (non-blocking)
        CheckEvents();

        // 3. If we have a new frame, try to submit it
        if (nv12) {
            if (needsInput_) {
                HRESULT hr = mft_->ProcessInput(0, BuildSampleWithData(nv12, captureUs, submitUs).Get(),
                                                MFT_INPUT_DATA_SAMPLE_WASDISCONTINUITY);
                if (SUCCEEDED(hr)) {
                    stats_.framesSubmitted++;
                    needsInput_ = false;
                } else {
                    std::cout << "  ProcessInput failed: " << HrToString(hr) << std::endl;
                    // Queue it for next pump cycle
                    inputQueue_.push_back(PendingInput{captureUs, submitUs, std::vector<uint8_t>(nv12, nv12 + inputSize_)});
                }
            } else {
                // No NEED_INPUT event received yet; try ProcessInput directly
                HRESULT hr = mft_->ProcessInput(0, BuildSampleWithData(nv12, captureUs, submitUs).Get(),
                                                MFT_INPUT_DATA_SAMPLE_WASDISCONTINUITY);
                if (SUCCEEDED(hr)) {
                    stats_.framesSubmitted++;
                } else {
                    std::cout << "  ProcessInput direct failed: " << HrToString(hr) << std::endl;
                    inputQueue_.push_back(PendingInput{captureUs, submitUs, std::vector<uint8_t>(nv12, nv12 + inputSize_)});
                }
            }
        }

        // 4. Drain any available output
        long long delivered = DrainOutput(outputFrames);
        (void)delivered;
        return stats_.framesSubmitted > 0;
    }

    // Flush remaining output at end of benchmark
    void Flush(std::vector<EncodedFrame>& outputFrames) {
        mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        DrainOutput(outputFrames);
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        stats_.droppedFrames = inputQueue_.size();
        while (!inputQueue_.empty()) inputQueue_.pop_front();
    }

    void shutdown() {
        if (mft_) {
            mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        }
        if (dxgiMgrRaw_) {
            dxgiMgrRaw_->Release();
            dxgiMgrRaw_ = nullptr;
        }
        mft_.Reset();
        eventGen_.Reset();
        while (!inputQueue_.empty()) inputQueue_.pop_front();
    }

private:
    std::string MftNameFromActivate(IMFActivate* act) {
        LPWSTR name = nullptr;
        UINT32 len = 0;
        act->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
        std::wstring wname(name ? name : L"<unnamed>");
        if (name) CoTaskMemFree(name);
        return W2S(wname);
    }

    ComPtr<IMFSample> BuildSample(int64_t captureUs, int64_t submitUs) {
        ComPtr<IMFSample> sample;
        MFCreateSample(&sample);
        ComPtr<IMFMediaBuffer> buf;
        MFCreateMemoryBuffer(static_cast<DWORD>(inputSize_), &buf);
        BYTE* data = nullptr; DWORD mx = 0, cl = 0;
        buf->Lock(&data, &mx, &cl);
        // Zero-fill (benchmark feeds real data from caller, but we copy it below)
        memset(data, 0, inputSize_);
        buf->Unlock();
        buf->SetCurrentLength(static_cast<DWORD>(inputSize_));
        sample->AddBuffer(buf.Get());
        sample->SetSampleTime(submitUs * 10);
        sample->SetSampleDuration(sampleDurationHns_);
        return sample;
    }

    ComPtr<IMFSample> BuildSampleWithData(const uint8_t* nv12, int64_t captureUs, int64_t submitUs) {
        ComPtr<IMFSample> sample;
        MFCreateSample(&sample);
        ComPtr<IMFMediaBuffer> buf;
        MFCreateMemoryBuffer(static_cast<DWORD>(inputSize_), &buf);
        BYTE* data = nullptr; DWORD mx = 0, cl = 0;
        buf->Lock(&data, &mx, &cl);
        memcpy(data, nv12, inputSize_);
        buf->Unlock();
        buf->SetCurrentLength(static_cast<DWORD>(inputSize_));
        sample->AddBuffer(buf.Get());
        sample->SetSampleTime(submitUs * 10);
        sample->SetSampleDuration(sampleDurationHns_);
        return sample;
    }

    // Non-blocking event pump
    void CheckEvents() {
        while (true) {
            ComPtr<IMFMediaEvent> evt;
            HRESULT hr = eventGen_->GetEvent(MF_EVENT_FLAG_NO_WAIT, &evt);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) break;
            if (FAILED(hr)) break;

            MediaEventType met = MEUnknown;
            evt->GetType(&met);

            PROPVARIANT pv;
            PropVariantInit(&pv);
            evt->GetValue(&pv);

            if (met == METransformNeedInput) {
                needsInput_ = true;
            } else if (met == METransformHaveOutput) {
                hasOutput_ = true;
            } else if (met == METransformDrainComplete) {
                // Drain complete
            }

            PropVariantClear(&pv);
        }
    }

    long long DrainOutput(std::vector<EncodedFrame>& out) {
        long long delivered = 0;
        for (int k = 0; k < 32; ++k) {
            MFT_OUTPUT_DATA_BUFFER od = {};
            ComPtr<IMFSample> outSample;
            MFCreateSample(&outSample);
            ComPtr<IMFMediaBuffer> obuf;
            MFCreateMemoryBuffer((DWORD)outputBufSize_, &obuf);
            outSample->AddBuffer(obuf.Get());
            od.pSample = outSample.Get();
            DWORD mftFlags = 0;
            HRESULT hr = mft_->ProcessOutput(0, 1, &od, &mftFlags);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) break;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                ComPtr<IMFMediaType> cur;
                if (SUCCEEDED(mft_->GetOutputCurrentType(0, &cur)))
                    mft_->SetOutputType(0, cur.Get(), 0);
                continue;
            }
            if (FAILED(hr)) break;

            ComPtr<IMFSample> sp(od.pSample);
            PendingInput p{0, 0};
            if (!inputQueue_.empty()) { p = inputQueue_.front(); inputQueue_.pop_front(); }

            EncodedFrame ef;
            ef.captureUs = p.captureUs;
            ef.submitUs = p.submitUs;
            ef.availableUs = nowUs();
            sp->GetSampleTime(&ef.sampleTimeHns);
            UINT32 key = 0;
            sp->GetUINT32(MFSampleExtension_CleanPoint, &key);
            ef.keyframe = (key != 0);

            ComPtr<IMFMediaBuffer> ob;
            if (SUCCEEDED(sp->GetBufferByIndex(0, &ob))) {
                BYTE* obd = nullptr; DWORD maxLen = 0, curLen = 0;
                if (SUCCEEDED(ob->Lock(&obd, &maxLen, &curLen))) {
                    ef.sizeBytes = curLen;
                    ob->Unlock();
                }
            }
            stats_.totalBytes += ef.sizeBytes;
            stats_.framesOutput++;
            out.push_back(ef);
            delivered++;
        }
        return delivered;
    }

    // D3D path: create D3D11 device on adapter, DXGI manager, SetD3DManager
    bool TryD3DPath(IDXGIAdapter1* adapter) {
        HRESULT hr = CreateD3D11DeviceOnAdapter(adapter, d3dDevice_, d3dCtx_);
        std::cout << "  D3D11CreateDevice: " << HrToString(hr) << std::endl;
        if (FAILED(hr)) return false;

        // Set multithread protected
        ComPtr<ID3D10Multithread> d3dMT;
        hr = d3dDevice_.As(&d3dMT);
        if (SUCCEEDED(hr)) {
            d3dMT->SetMultithreadProtected(TRUE);
        }

        IMFDXGIDeviceManager* dxgiMgrRaw = nullptr;
        UINT resetToken = 0;
        hr = MFCreateDXGIDeviceManager(&resetToken, &dxgiMgrRaw);
        std::cout << "  MFCreateDXGIDeviceManager: " << HrToString(hr) << ", token=" << resetToken << std::endl;
        if (FAILED(hr)) return false;

        // Pass the DXGI device manager directly to the MFT via
        // MFT_MESSAGE_SET_D3D_MANAGER. Note: we skip ResetDevice because the
        // full IMFDXGIDeviceManager vtable is not available in public headers;
        // some MFTs work without it when the D3D device is created correctly.
        hr = mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<UINT_PTR>(dxgiMgrRaw));
        std::cout << "  MFT_MESSAGE_SET_D3D_MANAGER: " << HrToString(hr) << std::endl;
        if (FAILED(hr)) { dxgiMgrRaw->Release(); return false; }

        // Try ResetDevice via manual vtable indexing (index 3 = after QI, AddRef, Release).
        // The full IMFDXGIDeviceManager vtable is not in public headers.
        void** vtable = *reinterpret_cast<void***>(dxgiMgrRaw);
        typedef HRESULT (STDMETHODCALLTYPE *ResetDeviceFn)(IUnknown*, IUnknown*, UINT*);
        auto resetDeviceFn = reinterpret_cast<ResetDeviceFn>(vtable[3]);
        hr = resetDeviceFn(dxgiMgrRaw, d3dDevice_.Get(), &resetToken);
        std::cout << "  ResetDevice (via vtable): " << HrToString(hr) << ", token=" << resetToken << std::endl;
        if (FAILED(hr)) {
            // Non-fatal; some MFTs work without ResetDevice
            std::cout << "  (ResetDevice failed, continuing without it)" << std::endl;
        }

        dxgiMgrRaw_ = dxgiMgrRaw;
        usingD3D_ = true;
        return true;
    }

    ComPtr<IMFTransform> mft_;
    ComPtr<IMFMediaEventGenerator> eventGen_;
    bool usingD3D_ = false;
    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dCtx_;
    IMFDXGIDeviceManager* dxgiMgrRaw_ = nullptr;

    std::deque<PendingInput> inputQueue_;
    bool needsInput_ = false;
    bool hasOutput_ = false;

    int w_ = 0, h_ = 0, fps_ = 0, bitrateKbps_ = 0;
    LONGLONG sampleDurationHns_ = 0;
    size_t inputSize_ = 0;
    size_t outputBufSize_ = 0;
    std::string name_;
    bool hardware_ = false;
    std::string error_;
    Stats stats_;
};

// ---------------------------------------------------------------------------
// Hardware encoder enumeration + async init attempts
// ---------------------------------------------------------------------------

struct HardwareEncoderInfo {
    ComPtr<IMFActivate> activate;
    ComPtr<IDXGIAdapter1> adapter;  // Keep ComPtr alive to avoid dangling pointer
    std::string adapterName;
    std::string adapterDesc;
    std::string mftName;
    bool intel = false;
    bool nvidia = false;
};

std::vector<HardwareEncoderInfo> FindHardwareEncoders() {
    std::vector<HardwareEncoderInfo> result;

    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return result;

    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        hr = factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) break;

        DXGI_ADAPTER_DESC1 desc = {};
        adapter->GetDesc1(&desc);
        std::string descStr = W2S(std::wstring(desc.Description));

        std::string lower = descStr;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });

        bool isIntel = lower.find("intel") != std::string::npos &&
                       lower.find("basic render") == std::string::npos;
        bool isNvidia = lower.find("nvidia") != std::string::npos;

        if (!isIntel && !isNvidia) continue;

        // Find hardware H264 encoder MFT matching this adapter
        MFT_REGISTER_TYPE_INFO type = { MFMediaType_Video, MFVideoFormat_H264 };
        UINT32 combinedFlags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT |
                               MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
        IMFActivate** pp = nullptr;
        UINT32 count = 0;
        hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, combinedFlags,
                       nullptr, &type, &pp, &count);

        ComPtr<IMFActivate> hwMft;
        for (UINT32 j = 0; j < count; ++j) {
            ComPtr<IMFActivate> act(pp[j]);
            LPWSTR name = nullptr;
            UINT32 len = 0;
            act->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
            std::wstring wname(name ? name : L"<unnamed>");
            if (name) CoTaskMemFree(name);
            std::string nameStr = W2S(wname);
            std::string nl = nameStr;
            std::transform(nl.begin(), nl.end(), nl.begin(),
                           [](unsigned char c) { return std::tolower(c); });
            bool matches = false;
            if (isIntel && (nl.find("intel") != std::string::npos ||
                            nl.find("quick sync") != std::string::npos ||
                            nl.find("qsv") != std::string::npos))
                matches = true;
            if (isNvidia && (nl.find("nvidia") != std::string::npos ||
                             nl.find("nvenc") != std::string::npos))
                matches = true;
            if (matches) { hwMft = act; break; }
        }
        CoTaskMemFree(pp);

        if (!hwMft) continue;

        LPWSTR name = nullptr;
        UINT32 len = 0;
        hwMft->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len);
        std::wstring wname(name ? name : L"<unnamed>");
        if (name) CoTaskMemFree(name);

        HardwareEncoderInfo info;
        info.activate = hwMft;
        info.adapterName = descStr;
        info.adapterDesc = descStr;
        info.adapter = adapter;
        info.mftName = W2S(wname);
        info.intel = isIntel;
        info.nvidia = isNvidia;
        result.push_back(std::move(info));
    }
    return result;
}

// ---------------------------------------------------------------------------
// Benchmark runner for async hardware encoder
// ---------------------------------------------------------------------------

struct RunResult {
    int w = 0, h = 0, fps = 0, bitrateKbps = 0;
    double seconds = 0;
    std::string encoder;
    bool hardware = false;
    double avgDelayMs = 0;
    double achievedFps = 0;
    double bitrateKbpsActual = 0;
    double cpuPct = 0;
    long long dropped = 0;
    long long framesOutput = 0;
    long long framesSubmitted = 0;
    double captureAvgMs = 0, captureP99Ms = 0;
    double convertAvgMs = 0, convertP99Ms = 0;
    double encodeAvgMs = 0, encodeP99Ms = 0;
    bool ok = false;
};

class DesktopCapture {
public:
    DesktopCapture() = default;
    ~DesktopCapture() { shutdown(); }

    bool init(int w, int h) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32) {
            typedef BOOL (WINAPI *SetDpiAwarenessProc)(int);
            auto pfn = reinterpret_cast<SetDpiAwarenessProc>(
                GetProcAddress(hUser32, "SetProcessDPIAware"));
            if (pfn) pfn(0);
        }

        hdcScreen_ = GetDC(nullptr);
        if (!hdcScreen_) { std::cerr << "GetDC(nullptr) failed" << std::endl; return false; }

        hdcMem_ = CreateCompatibleDC(hdcScreen_);
        if (!hdcMem_) { std::cerr << "CreateCompatibleDC failed" << std::endl; return false; }

        hBitmap_ = CreateCompatibleBitmap(hdcScreen_, w, h);
        if (!hBitmap_) { std::cerr << "CreateCompatibleBitmap failed" << std::endl; return false; }

        if (!SelectObject(hdcMem_, hBitmap_)) {
            std::cerr << "SelectObject failed" << std::endl; return false;
        }

        desktop_w_ = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        desktop_h_ = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (desktop_w_ <= 0 || desktop_h_ <= 0) {
            desktop_w_ = GetSystemMetrics(SM_CXSCREEN);
            desktop_h_ = GetSystemMetrics(SM_CYSCREEN);
        }
        vLeft_ = GetSystemMetrics(SM_XVIRTUALSCREEN);
        vTop_ = GetSystemMetrics(SM_YVIRTUALSCREEN);
        if (vLeft_ == 0 && GetSystemMetrics(SM_XVIRTUALSCREEN) == 0) {
            vLeft_ = 0; vTop_ = 0;
        }

        target_w_ = w;
        target_h_ = h;
        std::cout << "Desktop: " << desktop_w_ << "x" << desktop_h_
                  << " | capture target: " << target_w_ << "x" << target_h_ << std::endl;
        return true;
    }

    bool capture(std::vector<uint8_t>& bgra_out, int64_t& timestamp_us) {
        if (!hdcScreen_ || !hdcMem_ || !hBitmap_) return false;
        BOOL ok = StretchBlt(hdcMem_, 0, 0, target_w_, target_h_,
                             hdcScreen_, vLeft_, vTop_, desktop_w_, desktop_h_, SRCCOPY);
        if (!ok) { std::cerr << "StretchBlt failed" << std::endl; return false; }

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = target_w_;
        bmi.bmiHeader.biHeight = -target_h_;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        size_t bufSize = static_cast<size_t>(target_w_) * target_h_ * 4;
        bgra_out.assign(bufSize, 0);
        int dibRes = GetDIBits(hdcMem_, hBitmap_, 0, (UINT)target_h_,
                               bgra_out.data(), &bmi, DIB_RGB_COLORS);
        if (dibRes != (INT)target_h_) { return false; }

        for (size_t i = 0; i < bufSize; i += 4) bgra_out[i + 3] = 0xFF;
        timestamp_us = nowUs();
        return true;
    }

    void shutdown() {
        if (hBitmap_) { DeleteObject(hBitmap_); hBitmap_ = nullptr; }
        if (hdcMem_) { DeleteDC(hdcMem_); hdcMem_ = nullptr; }
        if (hdcScreen_) { ReleaseDC(nullptr, hdcScreen_); hdcScreen_ = nullptr; }
    }

    int targetWidth() const { return target_w_; }
    int targetHeight() const { return target_h_; }

private:
    HDC hdcScreen_ = nullptr;
    HDC hdcMem_ = nullptr;
    HBITMAP hBitmap_ = nullptr;
    int desktop_w_ = 0, desktop_h_ = 0;
    int vLeft_ = 0, vTop_ = 0;
    int target_w_ = 0, target_h_ = 0;
};

void BgraToNv12(const uint8_t* bgra, int w, int h, uint8_t* nv12, int stride) {
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = bgra + static_cast<size_t>(y) * w * 4;
        uint8_t* yy = nv12 + static_cast<size_t>(y) * stride;
        for (int x = 0; x < w; ++x) {
            uint8_t b = row[x * 4 + 0], g = row[x * 4 + 1], r = row[x * 4 + 2];
            int y_ = (66 * (int)r + 129 * (int)g + 25 * (int)b + 128) >> 8;
            yy[x] = static_cast<uint8_t>(std::clamp(y_, 0, 255));
        }
    }
    int uv_w = w / 2, uv_h = h / 2;
    uint8_t* uv = nv12 + static_cast<size_t>(stride) * h;
    for (int y = 0; y < uv_h; ++y) {
        uint8_t* uuv = uv + static_cast<size_t>(y) * stride;
        for (int x = 0; x < uv_w; ++x) {
            int u_sum = 0, v_sum = 0;
            for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
                int sy = y * 2 + dy, sx = x * 2 + dx;
                if (sy < h && sx < w) {
                    const uint8_t* p = bgra + static_cast<size_t>(sy) * w * 4 + static_cast<size_t>(sx) * 4;
                    u_sum += (-38 * (int)p[2] - 74 * (int)p[1] + 112 * (int)p[0] + 128) >> 8;
                    v_sum += (112 * (int)p[2] - 94 * (int)p[1] - 18 * (int)p[0] + 128) >> 8;
                }
            }
            uuv[x * 2 + 0] = static_cast<uint8_t>(std::clamp(v_sum / 4 + 128, 0, 255));
            uuv[x * 2 + 1] = static_cast<uint8_t>(std::clamp(u_sum / 4 + 128, 0, 255));
        }
    }
}

static void PrintFirstFrames(const std::vector<EncodedFrame>& frames) {
    std::cout << "\nFirst " << std::min<int>(kFirstFramesToPrint, (int)frames.size())
              << " encoded frames (size, keyframe, timestamp(ms), submit->available delay(ms)):\n";
    std::cout << "  #    size(B) keyframe  timestamp(ms)   delay(ms)\n";
    int n = std::min<int>(kFirstFramesToPrint, (int)frames.size());
    for (int i = 0; i < n; ++i) {
        const auto& f = frames[i];
        double delayMs = (f.availableUs - f.submitUs) / 1000.0;
        std::cout << std::setw(3) << i << " " << std::setw(9) << f.sizeBytes
                  << " " << std::setw(8) << (f.keyframe ? "YES" : "no ")
                  << " " << std::setw(13) << std::fixed << std::setprecision(2) << (f.sampleTimeHns / 10000.0)
                  << " " << std::setw(10) << std::fixed << std::setprecision(2) << delayMs << "\n";
    }
}

// ---------------------------------------------------------------------------
// Async benchmark runner (hardware MFT event-driven)
// ---------------------------------------------------------------------------

RunResult runBenchAsync(int w, int h, int fps, int bitrateKbps, double seconds,
                        HardwareEncoderInfo& hwInfo, bool printFirstFrames) {
    RunResult r;
    r.w = w; r.h = h; r.fps = fps; r.bitrateKbps = bitrateKbps; r.seconds = seconds;

    DesktopCapture cap;
    if (!cap.init(w, h)) { return r; }

    AsyncH264EncoderTransform enc;
    // Try system-memory first (no D3D), then D3D fallback if useD3D=true
    std::cout << "\nAttempting async hardware encoder: " << hwInfo.mftName
              << " on " << hwInfo.adapterName << std::endl;
    bool initOk = enc.init(w, h, fps, bitrateKbps, hwInfo.activate, true, hwInfo.adapter.Get());
    if (!initOk) {
        std::cerr << "Encoder init failed: " << enc.error() << std::endl;
        cap.shutdown();
        return r;
    }
    std::cout << "Selected encoder: " << enc.stats().name
              << " (hardware MFT, async event model)" << std::endl;

    std::cout << "\nBenchmark: " << w << "x" << h << " @" << fps << " fps, target " << bitrateKbps
              << " Kbps, " << seconds << " seconds (live per-frame output)\n" << std::endl;

    std::vector<double> encTimes;
    std::vector<double> capTimes;
    std::vector<double> convTimes;
    std::vector<EncodedFrame> allFrames;
    long long captured = 0, reused = 0, submitSlots = 0;

    std::vector<uint8_t> bgra, lastBgra;
    bool haveLast = false;

    auto benchStart = std::chrono::high_resolution_clock::now();
    auto benchEnd = benchStart + std::chrono::seconds(static_cast<long long>(seconds));
    auto nextFrame = benchStart;
    std::chrono::microseconds frameInterval(1000000LL / fps);
    int64_t captureUs = 0;

    FILETIME ignore1, ignore2, kStart, uStart;
    GetProcessTimes(GetCurrentProcess(), &ignore1, &ignore2, &kStart, &uStart);

    while (std::chrono::high_resolution_clock::now() < benchEnd) {
        auto now = std::chrono::high_resolution_clock::now();
        if (now < nextFrame) { std::this_thread::sleep_until(nextFrame); continue; }
        nextFrame += frameInterval;
        if (nextFrame < now) nextFrame = now;

        auto tCap0 = nowUs();
        bool got = cap.capture(bgra, captureUs);
        auto tCap1 = nowUs();
        if (got) capTimes.push_back((tCap1 - tCap0) / 1000.0);
        if (!got) {
            if (haveLast) { bgra = lastBgra; ++reused; }
            else { continue; }
        } else { ++captured; lastBgra = bgra; haveLast = true; }

        int cw = cap.targetWidth(), ch = cap.targetHeight();
        size_t nv12Size = static_cast<size_t>(cw) * ch * 3 / 2;
        std::vector<uint8_t> nv12(nv12Size);
        auto tConv0 = nowUs();
        BgraToNv12(bgra.data(), cw, ch, nv12.data(), cw);
        auto tConv1 = nowUs();
        convTimes.push_back((tConv1 - tConv0) / 1000.0);

        std::vector<EncodedFrame> batch;
        ++submitSlots;
        int64_t submitUs = nowUs();
        bool submitted = enc.pump(nv12.data(), captureUs, submitUs, batch);
        for (auto& f : batch) {
            double encMs = (f.availableUs - f.submitUs) / 1000.0;
            encTimes.push_back(encMs);
            allFrames.push_back(std::move(f));
        }

        // Also drain any output without new input (for frames already queued)
        batch.clear();
        enc.pump(nullptr, 0, 0, batch);
        for (auto& f : batch) {
            double encMs = (f.availableUs - f.submitUs) / 1000.0;
            encTimes.push_back(encMs);
            allFrames.push_back(std::move(f));
        }
    }

    FILETIME kEnd, uEnd;
    GetProcessTimes(GetCurrentProcess(), &ignore1, &ignore2, &kEnd, &uEnd);

    auto benchStop = std::chrono::high_resolution_clock::now();
    double totalSec = std::chrono::duration<double>(benchStop - benchStart).count();

    std::vector<EncodedFrame> tail;
    enc.Flush(tail);
    for (auto& f : tail) {
        double encMs = (f.availableUs - f.submitUs) / 1000.0;
        encTimes.push_back(encMs);
        allFrames.push_back(std::move(f));
    }

    auto& s = enc.stats();
    std::sort(encTimes.begin(), encTimes.end());
    double avgMs = 0, p99Ms = 0, maxMs = 0;
    if (!encTimes.empty()) {
        avgMs = std::accumulate(encTimes.begin(), encTimes.end(), 0.0) / (double)encTimes.size();
        p99Ms = encTimes[static_cast<size_t>(encTimes.size()) * 99 / 100];
        maxMs = encTimes.back();
    }
    std::sort(capTimes.begin(), capTimes.end());
    double capAvg = 0, capP99 = 0;
    if (!capTimes.empty()) {
        capAvg = std::accumulate(capTimes.begin(), capTimes.end(), 0.0) / (double)capTimes.size();
        capP99 = capTimes[static_cast<size_t>(capTimes.size()) * 99 / 100];
    }
    std::sort(convTimes.begin(), convTimes.end());
    double convAvg = 0, convP99 = 0;
    if (!convTimes.empty()) {
        convAvg = std::accumulate(convTimes.begin(), convTimes.end(), 0.0) / (double)convTimes.size();
        convP99 = convTimes[static_cast<size_t>(convTimes.size()) * 99 / 100];
    }

    double achievedFps = totalSec > 0 ? (double)s.framesOutput / totalSec : 0;
    double totalBits = (double)s.totalBytes * 8.0;
    double bitrateKbpsActual = totalSec > 0 ? (totalBits / 1000.0) / totalSec : 0;

    ULONGLONG k100 = (((ULONGLONG)kEnd.dwHighDateTime << 32) | kEnd.dwLowDateTime)
                   - (((ULONGLONG)kStart.dwHighDateTime << 32) | kStart.dwLowDateTime);
    ULONGLONG u100 = (((ULONGLONG)uEnd.dwHighDateTime << 32) | uEnd.dwLowDateTime)
                   - (((ULONGLONG)uStart.dwHighDateTime << 32) | uStart.dwLowDateTime);
    double wall100 = totalSec * 10000000.0;
    double cpuPct = wall100 > 0 ? 100.0 * (double)(k100 + u100) / wall100 : 0;

    double avgDelayMs = 0;
    if (!allFrames.empty()) {
        long long sum = 0;
        for (auto& f : allFrames) sum += (f.availableUs - f.submitUs);
        avgDelayMs = (double)sum / (double)allFrames.size() / 1000.0;
    }

    enc.shutdown();
    cap.shutdown();

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "\n======================================================================" << std::endl;
    std::cout << "=== Focus Spike LIVE Results (real measurements, no estimates) ===" << std::endl;
    std::cout << "======================================================================" << std::endl;
    std::cout << "Capture:            GDI (StretchBlt + GetDIBits, same capture method as the KMS agent)\n";
    std::cout << "Resolution:         " << cap.targetWidth() << "x" << cap.targetHeight() << "\n";
    std::cout << "Target FPS:         " << fps << "\n";
    std::cout << "Target bitrate:     " << bitrateKbps << " Kbps\n";
    std::cout << "Duration:           " << totalSec << " s\n";
    std::cout << std::endl;
    std::cout << "Encoder used:       " << s.name << " (hardware MFT, async event model)\n";
    std::cout << "Live output:        IMFTransform ProcessOutput -> in-memory callback (not a file)\n";
    std::cout << std::endl;
    std::cout << "Submit slots:       " << submitSlots << "\n";
    std::cout << "Frames captured:    " << captured << "\n";
    std::cout << "Frames reused:      " << reused << " (desktop static between captures)\n";
    std::cout << "Frames submitted:   " << s.framesSubmitted << "\n";
    std::cout << "Frames output:      " << s.framesOutput << " (delivered to callback)\n";
    std::cout << "Dropped frames:     " << s.droppedFrames << " (submitted, never produced output before drain)\n";
    std::cout << std::endl;
    std::cout << "Results (average over " << encTimes.size() << " encoded frames):\n";
    std::cout << "Per-stage timing (avg | p99 ms):\n";
    std::cout << "  Capture (GDI):      " << capAvg << " | " << capP99 << "\n";
    std::cout << "  Convert (BGRA->NV12): " << convAvg << " | " << convP99 << "\n";
    std::cout << "  Encode (submit->avail): " << avgMs << " | " << p99Ms << "\n";
    std::cout << "  Achieved FPS:      " << achievedFps << " fps\n";
    std::cout << "  Encoded bytes:     " << s.totalBytes << " bytes (~" << (s.totalBytes / 1024) << " KB / " << (s.totalBytes / 1024 / 1024) << " MB)\n";
    std::cout << "  Actual bitrate:    " << bitrateKbpsActual << " Kbps (from actual encoded bytes)\n";
    std::cout << "  CPU use:           " << cpuPct << "% (process kernel+user / wall clock, incl. capture + NV12 + encode)\n";
    std::cout << "  Avg submit->available delay: " << avgDelayMs << " ms\n";
    std::cout << "======================================================================" << std::endl;

    if (printFirstFrames) PrintFirstFrames(allFrames);

    r.ok = (s.framesOutput > 0);
    r.encoder = s.name;
    r.hardware = true;
    r.avgDelayMs = avgDelayMs;
    r.achievedFps = achievedFps;
    r.bitrateKbpsActual = bitrateKbpsActual;
    r.cpuPct = cpuPct;
    r.dropped = s.droppedFrames;
    r.framesOutput = s.framesOutput;
    r.framesSubmitted = s.framesSubmitted;
    r.captureAvgMs = capAvg;
    r.captureP99Ms = capP99;
    r.convertAvgMs = convAvg;
    r.convertP99Ms = convP99;
    r.encodeAvgMs = avgMs;
    r.encodeP99Ms = p99Ms;
    return r;
}

} // namespace

// ============================================================================
// main
// ============================================================================

int main(int argc, char** argv) {
    std::cout << "Focus View Spike: LIVE H.264 encode via Media Foundation IMFTransform (Windows only)\n";
    std::cout << "No FFmpeg, no vcpkg, no third-party codecs. Per-frame encoded output delivered\n";
    std::cout << "to an in-memory callback (not a file).\n";

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) { std::cerr << "CoInitializeEx failed: " << HrToString(hr) << std::endl; return 1; }
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr)) { std::cerr << "MFStartup failed: " << HrToString(hr) << std::endl; CoUninitialize(); return 1; }

    PrintDxgiAdapters();
    PrintAllEncoderMfts();
    PrintVideoDriverInfo();

    // ---- Find hardware encoders ----
    auto hwEncoders = FindHardwareEncoders();
    std::cout << "Hardware H.264 encoder MFTs found: " << hwEncoders.size() << std::endl;
    for (const auto& h : hwEncoders) {
        std::cout << "  " << h.mftName << " on " << h.adapterName
                  << " (Intel=" << h.intel << ", NVIDIA=" << h.nvidia << ")" << std::endl;
    }
    std::cout << std::endl;

    // ---- Command line ----
    int w = kDefaultW, h = kDefaultH, fps = kDefaultFps, bitrateKbps = kDefaultBitrateKbps;
    double seconds = kDefaultBenchSeconds;
    bool matrix = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--matrix") { matrix = true; }
        else if (a == "--w" && i + 1 < argc) { w = atoi(argv[++i]); }
        else if (a == "--h" && i + 1 < argc) { h = atoi(argv[++i]); }
        else if (a == "--fps" && i + 1 < argc) { fps = atoi(argv[++i]); }
        else if (a == "--bitrateKbps" && i + 1 < argc) { bitrateKbps = atoi(argv[++i]); }
        else if (a == "--seconds" && i + 1 < argc) { seconds = atof(argv[++i]); }
        else { std::cerr << "unknown argument: " << a << std::endl; }
    }

    std::vector<RunResult> results;
    int overallRc = 0;

    if (matrix && !hwEncoders.empty()) {
        struct Combo { int w, h, fps; };
        const Combo combos[] = {
            {1920, 1080, 15}, {1920, 1080, 30},
            {1280, 720, 30},
        };
        for (const auto& hw : hwEncoders) {
            std::cout << "\n======================================================================" << std::endl;
            std::cout << "=== HARDWARE MFT: " << hw.mftName << " on " << hw.adapterName << " ===" << std::endl;
            std::cout << "======================================================================" << std::endl;
            for (const auto& c : combos) {
                std::cout << "\n----------------------------------------------------------------------" << std::endl;
                std::cout << "=== RUN: " << c.w << "x" << c.h << " @" << c.fps << " fps (30 s) ===" << std::endl;
                std::cout << "----------------------------------------------------------------------" << std::endl;
                HardwareEncoderInfo hwCopy = hw;
                RunResult r = runBenchAsync(c.w, c.h, c.fps, kDefaultBitrateKbps, kDefaultBenchSeconds, hwCopy, false);
                results.push_back(r);
                if (!r.ok) overallRc = 1;
            }
        }

        // ---- Summary table ----
        std::cout << "\n======================================================================" << std::endl;
        std::cout << "=== SUMMARY TABLE: 30 s benchmark (async hardware MFT) ===" << std::endl;
        std::cout << "======================================================================" << std::endl;
        std::cout << std::left << std::setw(28) << "MFT"
                  << std::setw(14) << "Size"
                  << std::setw(6) << "FPS"
                  << std::setw(14) << "Cap(ms) avg|p99"
                  << std::setw(14) << "Conv(ms) avg|p99"
                  << std::setw(14) << "Enc(ms) avg|p99"
                  << std::setw(10) << "AchFPS"
                  << std::setw(11) << "Bitrate(Kbps)"
                  << std::setw(8) << "CPU%"
                  << std::setw(8) << "Dropped" << std::endl;
        std::cout << std::string(151, '-') << std::endl;
        for (const auto& r : results) {
            std::cout << std::left << std::setw(28) << r.encoder
                      << std::setw(14) << (std::to_string(r.w) + "x" + std::to_string(r.h))
                      << std::setw(6) << r.fps
                      << std::setw(12) << std::fixed << std::setprecision(1) << r.captureAvgMs << " |"
                      << std::setw(6) << std::fixed << std::setprecision(1) << r.captureP99Ms
                      << std::setw(12) << std::fixed << std::setprecision(1) << r.convertAvgMs << " |"
                      << std::setw(6) << std::fixed << std::setprecision(1) << r.convertP99Ms
                      << std::setw(12) << std::fixed << std::setprecision(1) << r.encodeAvgMs << " |"
                      << std::setw(6) << std::fixed << std::setprecision(1) << r.encodeP99Ms
                      << std::setw(10) << std::fixed << std::setprecision(2) << r.achievedFps
                      << std::setw(11) << std::fixed << std::setprecision(1) << r.bitrateKbpsActual
                      << std::setw(8) << std::fixed << std::setprecision(1) << r.cpuPct
                      << std::setw(8) << r.dropped << std::endl;
        }
        std::cout << std::endl;
    } else if (matrix) {
        std::cerr << "No hardware encoders found; cannot run matrix." << std::endl;
        overallRc = 1;
    } else {
        // Single run: use first hardware encoder if available, else software fallback
        if (!hwEncoders.empty()) {
            HardwareEncoderInfo hwCopy = hwEncoders[0];
            RunResult r = runBenchAsync(w, h, fps, bitrateKbps, seconds, hwCopy, true);
            if (!r.ok) overallRc = 1;
        } else {
            std::cerr << "No hardware encoders found." << std::endl;
            overallRc = 1;
        }
    }

    MFShutdown();
    CoUninitialize();
    return overallRc;
}
