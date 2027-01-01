// See f4up.h. The shader header (kUpConvertCs) comes from rhi\build.ps1.
#include "f4up.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "up_convert_cs.h"
#ifdef F4UP_FSR
#include "api/include/dx12/ffx_api_dx12.h"
#include "upscalers/include/ffx_upscale.h"
#endif
#ifdef F4UP_XESS
#include "xess/xess_d3d12.h"
#endif
using Microsoft::WRL::ComPtr;

namespace f4up {

static const float kRatio[4] = { 1.0f, 1.5f, 1.7f, 2.0f };
void RenderSize(int mode, UINT outW, UINT outH, unsigned* w, unsigned* h)
{
    const float r = kRatio[mode < 0 || mode > 3 ? 0 : mode]; *w = (unsigned)(outW / r); *h = (unsigned)(outH / r);
}
static int ModeOf(UINT renderH, UINT outH) { const float r = renderH ? (float)outH / (float)renderH : 1; return r < 1.1f ? 0 : r < 1.6f ? 1 : r < 1.85f ? 2 : 3; }

static Upscaler::LogFn g_say;
void Upscaler::Say(const char* fmt, ...)
{
    if (!log_) return; char text[600]; va_list a; va_start(a, fmt); vsnprintf(text, sizeof text, fmt, a); va_end(a); log_(text);
}
static HMODULE Beside(const char* dll)   // from beside the executable and nowhere else
{
    char path[MAX_PATH]; const DWORD n = GetModuleFileNameA(nullptr, path, sizeof path); char* slash = n && n < sizeof path ? strrchr(path, '\\') : nullptr;
    if (!slash || (size_t)(slash + 1 - path) + strlen(dll) >= sizeof path) return nullptr;
    strcpy_s(slash + 1, sizeof path - (size_t)(slash + 1 - path), dll);
    return LoadLibraryExA(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}

#ifdef F4UP_FSR
static struct { PfnFfxCreateContext create; PfnFfxDestroyContext destroy; PfnFfxConfigure configure; PfnFfxQuery query; PfnFfxDispatch dispatch; } ffx;
static void FsrMessage(uint32_t type, const wchar_t* message)
{
    static int said = 0; if (said++ >= 10 || !g_say) return; char t[500]; snprintf(t, sizeof t, "FSR says (%s): %ls", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", message ? message : L""); g_say(t);
}
#endif
#ifdef F4UP_XESS
#define XESS_FUNCTIONS(X) X(xessGetVersion) X(xessD3D12CreateContext) X(xessDestroyContext) X(xessD3D12Init) X(xessD3D12Execute) X(xessSetVelocityScale) X(xessForceLegacyScaleFactors) X(xessGetProperties) X(xessIsOptimalDriver) X(xessSetLoggingCallback)
static struct {
#define X(f) decltype(&::f) f;
    XESS_FUNCTIONS(X)
#undef X
} xess;
static void XessMessage(const char* message, xess_logging_level_t) { static int said = 0; if (said++ >= 40 || !g_say) return; char t[500]; snprintf(t, sizeof t, "XeSS says: %s", message ? message : ""); g_say(t); }
#endif

bool Upscaler::Init(ID3D12Device* device, Kind kind, LogFn log)
{
    log_ = g_say = log; device_ = device; kind_ = kind; ready_ = false; snprintf(name_, sizeof name_, "%s", kind == kFsr ? "FSR" : "XeSS");
    if (!device) { snprintf(why_, sizeof why_, "no Direct3D 12 device"); return false; }
    if (kind == kFsr) {
#ifdef F4UP_FSR
        const HMODULE m = Beside("amd_fidelityfx_loader_dx12.dll");
        if (!m) { snprintf(why_, sizeof why_, "amd_fidelityfx_loader_dx12.dll is not beside the executable (error %lu)", GetLastError()); return false; }
        ffx = { (PfnFfxCreateContext)GetProcAddress(m, "ffxCreateContext"), (PfnFfxDestroyContext)GetProcAddress(m, "ffxDestroyContext"), (PfnFfxConfigure)GetProcAddress(m, "ffxConfigure"), (PfnFfxQuery)GetProcAddress(m, "ffxQuery"), (PfnFfxDispatch)GetProcAddress(m, "ffxDispatch") };
        if (!ffx.create || !ffx.destroy || !ffx.query || !ffx.dispatch) { snprintf(why_, sizeof why_, "AMD's loader lacks the functions this was written for"); return false; }
        const char* names[16] = {}; uint64_t ids[16] = {}, count = 16;
        ffxQueryDescGetVersions q = {}; q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS; q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE; q.device = device; q.outputCount = &count; q.versionIds = ids; q.versionNames = names;
        const ffxReturnCode_t r = ffx.query(nullptr, &q.header);
        if (r != FFX_API_RETURN_OK || !count) { snprintf(why_, sizeof why_, "AMD's loader offers no upscaler for this card (code %u; is amd_fidelityfx_upscaler_dx12.dll beside it?)", r); return false; }
        char all[256] = ""; for (uint64_t i = 0; i < count && i < 16; ++i) if (names[i]) { strncat_s(all, i ? ", " : "", _TRUNCATE); strncat_s(all, names[i], _TRUNCATE); }
        // F4RHI_FSR_VERSION=3.1 (or any start of a version's number): the newest of the listed versions that begins so. FSR 3.1 is the lighter one on cards that run the machine-learning model too.
        char want[16] = ""; if (GetEnvironmentVariableA("F4RHI_FSR_VERSION", want, sizeof want) >= sizeof want) want[0] = 0;
        fsrVersion_ = 0; const char* taken = "the newest"; const size_t len = strlen(want);
        for (uint64_t i = 0; len && i < count && i < 16 && !fsrVersion_; ++i) if (names[i] && !strncmp(names[i], want, len) && (!names[i][len] || names[i][len] == '.' || want[len - 1] == '.')) { fsrVersion_ = ids[i]; taken = names[i]; }
        Say("FSR: versions this card can run: %s (%s is taken%s%s)", all, taken, len && !fsrVersion_ ? "; none matches F4RHI_FSR_VERSION=" : "", len && !fsrVersion_ ? want : "");
#else
        snprintf(why_, sizeof why_, "this build has no FSR (no FidelityFX SDK at build time)"); return false;
#endif
    } else {
#ifdef F4UP_XESS
        const HMODULE m = Beside("libxess.dll");
        if (!m) { snprintf(why_, sizeof why_, "libxess.dll is not beside the executable (error %lu)", GetLastError()); return false; }
        bool all = true;
#define X(f) xess.f = (decltype(xess.f))GetProcAddress(m, #f); all = all && xess.f;
        XESS_FUNCTIONS(X)
#undef X
        if (!all) { snprintf(why_, sizeof why_, "libxess.dll lacks functions this was written for"); return false; }
        xess_version_t v = {}; xess.xessGetVersion(&v); snprintf(name_, sizeof name_, "XeSS %u.%u.%u", v.major, v.minor, v.patch);
        xess_context_handle_t c = nullptr; const xess_result_t r = xess.xessD3D12CreateContext(device, &c);   // only to ask: the one in use is made by the thread that draws
        if (r < 0 || !c) { snprintf(why_, sizeof why_, "%s does not run on this card or driver (code %d)", name_, (int)r); return false; }
        Say("XeSS: version %u.%u.%u, driver %s", v.major, v.minor, v.patch, xess.xessIsOptimalDriver(c) == XESS_RESULT_WARNING_OLD_DRIVER ? "older than Intel recommends" : "good");
        xess.xessDestroyContext(c);
#else
        snprintf(why_, sizeof why_, "this build has no XeSS (no XeSS SDK at build time)"); return false;
#endif
    }
    if (!pso_) {
        D3D12_DESCRIPTOR_RANGE r[2] = {}; r[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; r[0].NumDescriptors = 2; r[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; r[1].NumDescriptors = 2; r[1].OffsetInDescriptorsFromTableStart = 2;
        D3D12_ROOT_PARAMETER p[2] = {}; p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[0].Constants.Num32BitValues = 4;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[1].DescriptorTable.NumDescriptorRanges = 2; p[1].DescriptorTable.pDescriptorRanges = r;
        D3D12_ROOT_SIGNATURE_DESC d = {}; d.NumParameters = 2; d.pParameters = p; ComPtr<ID3DBlob> blob, err; HRESULT hr;
        D3D12_COMPUTE_PIPELINE_STATE_DESC c = {}; c.CS.pShaderBytecode = kUpConvertCs; c.CS.BytecodeLength = sizeof kUpConvertCs;
        D3D12_DESCRIPTOR_HEAP_DESC h = {}; h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; h.NumDescriptors = 32 * 4; h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(hr = D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, &err)) || FAILED(hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_))) ||
            (c.pRootSignature = root_.Get(), FAILED(hr = device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap_)))) || FAILED(hr = device->CreateComputePipelineState(&c, IID_PPV_ARGS(&pso_)))) {
            pso_.Reset(); snprintf(why_, sizeof why_, "the conversion pass cannot be made, 0x%08lx", hr); return false; }
        inc_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    ready_ = true; why_[0] = 0; return true;
}

bool Upscaler::Texture(ComPtr<ID3D12Resource>& t, UINT w, UINT h, DXGI_FORMAT f)
{
    if (t) { const D3D12_RESOURCE_DESC have = t->GetDesc(); if (have.Width == w && have.Height == h && have.Format == f) return true; }
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = f; d.SampleDesc.Count = 1; d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    t.Reset(); const HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&t));
    if (FAILED(hr)) { snprintf(why_, sizeof why_, "a %ux%u texture cannot be made, 0x%08lx", w, h, hr); return false; }
    return true;
}

void Upscaler::Release()
{
#ifdef F4UP_FSR
    if (kind_ == kFsr && context_) { ffxContext c = context_; ffx.destroy(&c, nullptr); }
#endif
#ifdef F4UP_XESS
    if (kind_ == kXess && context_) xess.xessDestroyContext(static_cast<xess_context_handle_t>(context_));
#endif
    context_ = nullptr; made_ = false; vram_ = 0; colour_.Reset(); depth_.Reset(); output_.Reset();
}

bool Upscaler::Ensure(const f4dlss::Inputs& in)
{
    if (!ready_) return false;
    if (Fits(in)) return true;
    Release(); hdrSignal_ = in.rrHeadroom > 1;
    if (!Texture(colour_, in.renderW, in.renderH, DXGI_FORMAT_R16G16B16A16_FLOAT) || !Texture(depth_, in.renderW, in.renderH, DXGI_FORMAT_R32_FLOAT) || !Texture(output_, in.outW, in.outH, DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
    char e[8] = ""; const bool check = GetEnvironmentVariableA("F4RHI_UPSCALER_CHECK", e, sizeof e) && e[0] == '1';   // F4RHI_UPSCALER_CHECK=1 (diagnostic): the maker's own checks of the inputs, said in the log
    const char* const modes[] = { "native", "quality", "balanced", "performance" }; const int mode = ModeOf(in.renderH, in.outH); int code = -1;
#ifdef F4UP_FSR
    if (kind_ == kFsr) {
        ffxCreateBackendDX12Desc back = {}; back.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12; back.device = device_.Get();
        ffxCreateContextDescUpscaleVersion version = {}; version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION; version.version = FFX_UPSCALER_VERSION; version.header.pNext = &back.header;
        ffxCreateContextDescUpscale d = {}; d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE; d.header.pNext = &version.header;
        d.maxRenderSize = { in.renderW, in.renderH }; d.maxUpscaleSize = { in.outW, in.outH }; d.fpMessage = FsrMessage;
        d.flags = (in.hdr || hdrSignal_ ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : 0) | (in.autoExposure ? FFX_UPSCALE_ENABLE_AUTO_EXPOSURE : 0) | (in.depthInverted ? FFX_UPSCALE_ENABLE_DEPTH_INVERTED : 0) |
                  (in.mvAtOutputSize ? FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS : 0) | (in.mvJittered ? FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION : 0) | (check ? FFX_UPSCALE_ENABLE_DEBUG_CHECKING : 0);
        ffxOverrideVersion pick = {}; pick.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION; pick.versionId = fsrVersion_; if (fsrVersion_) back.header.pNext = &pick.header;
        ffxContext c = nullptr; code = (int)ffx.create(&c, &d.header, nullptr);
        if (code == FFX_API_RETURN_OK && c) { context_ = c;
            ffxQueryGetProviderVersion v = {}; v.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION; if (ffx.query(&c, &v.header) == FFX_API_RETURN_OK && v.versionName) snprintf(name_, sizeof name_, "FSR %s", v.versionName);
            FfxApiEffectMemoryUsage use = {}; ffxQueryDescUpscaleGetGPUMemoryUsage m = {}; m.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE; m.gpuMemoryUsageUpscaler = &use; if (ffx.query(&c, &m.header) == FFX_API_RETURN_OK) vram_ = use.totalUsageInBytes;
            Say("%s: %ux%u -> %ux%u (%s), flags 0x%x", name_, in.renderW, in.renderH, in.outW, in.outH, modes[mode], d.flags); }
    }
#endif
#ifdef F4UP_XESS
    if (kind_ == kXess) {
        xess_context_handle_t c = nullptr; code = (int)xess.xessD3D12CreateContext(device_.Get(), &c);
        if (code >= 0 && c) { context_ = c;
            xess.xessSetLoggingCallback(c, check ? XESS_LOGGING_LEVEL_DEBUG : XESS_LOGGING_LEVEL_ERROR, XessMessage);
            xess.xessForceLegacyScaleFactors(c, true);   // the ratios the other two makers use for the same names (1.5, 1.7, 2); Intel's own newer ones are 1.7, 2, 2.3
            static const xess_quality_settings_t q[] = { XESS_QUALITY_SETTING_AA, XESS_QUALITY_SETTING_QUALITY, XESS_QUALITY_SETTING_BALANCED, XESS_QUALITY_SETTING_PERFORMANCE };
            xess_d3d12_init_params_t p = {}; p.outputResolution = { in.outW, in.outH }; p.qualitySetting = q[mode];
            p.initFlags = (in.mvAtOutputSize ? XESS_INIT_FLAG_HIGH_RES_MV : 0) | (in.depthInverted ? XESS_INIT_FLAG_INVERTED_DEPTH : 0) | (in.mvJittered ? XESS_INIT_FLAG_JITTERED_MV : 0) | (in.autoExposure ? XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE : 0);
            code = (int)xess.xessD3D12Init(c, &p);
            if (code >= 0) { xess_properties_t h = {}; if (xess.xessGetProperties(c, &p.outputResolution, &h) >= 0) vram_ = h.tempBufferHeapSize + h.tempTextureHeapSize;
                Say("%s: %ux%u -> %ux%u (%s), flags 0x%x", name_, in.renderW, in.renderH, in.outW, in.outH, modes[mode], p.initFlags); }
        }
    }
#endif
    if (code != 0 && !(kind_ == kXess && code > 0)) { Release(); snprintf(why_, sizeof why_, "%s could not be set up for %ux%u -> %ux%u (code %d)", name_, in.renderW, in.renderH, in.outW, in.outH, code); return false; }
    key_ = f4dlss::KeyOf(in, false); made_ = true; return true;
}

static DXGI_FORMAT ReadFormat(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    default: return f;
    }
}
static void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER x = {}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; x.Transition.pResource = r; x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; x.Transition.StateBefore = a; x.Transition.StateAfter = b; list->ResourceBarrier(1, &x);
}
void Upscaler::Convert(ID3D12GraphicsCommandList* list, ID3D12Resource* colour, ID3D12Resource* depth, ID3D12Resource* outColour, ID3D12Resource* outDepth, UINT w, UINT h, UINT flags)
{
    set_ = (set_ + 1) % 32;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap_->GetCPUDescriptorHandleForHeapStart(); cpu.ptr += (SIZE_T)set_ * 4 * inc_; D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap_->GetGPUDescriptorHandleForHeapStart(); gpu.ptr += (UINT64)set_ * 4 * inc_;
    ID3D12Resource* const in[2] = { colour, depth }; ID3D12Resource* const out[2] = { outColour, outDepth };
    for (int i = 0; i < 2; ++i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC v = {}; v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = 1; v.Format = in[i] ? ReadFormat(in[i]->GetDesc().Format) : DXGI_FORMAT_R32_FLOAT;
        device_->CreateShaderResourceView(in[i], &v, cpu); cpu.ptr += inc_; }
    for (int i = 0; i < 2; ++i) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC v = {}; v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; v.Format = out[i] ? ReadFormat(out[i]->GetDesc().Format) : DXGI_FORMAT_R32_FLOAT;
        device_->CreateUnorderedAccessView(out[i], nullptr, &v, cpu); cpu.ptr += inc_; }
    ID3D12DescriptorHeap* heaps[] = { heap_.Get() }; list->SetDescriptorHeaps(1, heaps); list->SetComputeRootSignature(root_.Get()); list->SetPipelineState(pso_.Get());
    const UINT c[4] = { w, h, flags, 0 }; list->SetComputeRoot32BitConstants(0, 4, c, 0); list->SetComputeRootDescriptorTable(1, gpu); list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
}

bool Upscaler::Evaluate(ID3D12GraphicsCommandList* list, const f4dlss::Inputs& in, const Camera& camera)
{
    if (!made_ || !in.color || !in.depth || !in.motion || !in.output) return false;
    const D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS; const UINT linear = in.hdr ? 2u : 0u; int code = -1;
    Barrier(list, colour_.Get(), kRead, kWrite); Barrier(list, depth_.Get(), kRead, kWrite);
    Convert(list, in.color, in.depth, colour_.Get(), depth_.Get(), in.renderW, in.renderH, linear);
    Barrier(list, colour_.Get(), kWrite, kRead); Barrier(list, depth_.Get(), kWrite, kRead); Barrier(list, output_.Get(), kRead, kWrite);
#ifdef F4UP_FSR
    if (kind_ == kFsr) {
        ffxDispatchDescUpscale d = {}; d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE; d.commandList = list;
        d.color = ffxApiGetResourceDX12(colour_.Get()); d.depth = ffxApiGetResourceDX12(depth_.Get()); d.motionVectors = ffxApiGetResourceDX12(in.motion); d.output = ffxApiGetResourceDX12(output_.Get(), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.jitterOffset = { in.jitterX, in.jitterY }; d.motionVectorScale = { in.mvScaleX, in.mvScaleY }; d.renderSize = { in.renderW, in.renderH }; d.upscaleSize = { in.outW, in.outH };
        d.enableSharpening = sharpness_ > 0; d.sharpness = sharpness_; d.frameTimeDelta = in.frameMs > 0 ? in.frameMs : 16.6f; d.preExposure = 1; d.reset = in.reset;
        d.cameraNear = camera.nearZ; d.cameraFar = camera.farZ; d.cameraFovAngleVertical = camera.fovY; d.viewSpaceToMetersFactor = 0.0142875f;   // 70 units a metre
        ffxContext c = context_; code = (int)ffx.dispatch(&c, &d.header);
    }
#endif
#ifdef F4UP_XESS
    if (kind_ == kXess) {
        const xess_context_handle_t c = static_cast<xess_context_handle_t>(context_); xess.xessSetVelocityScale(c, in.mvScaleX, in.mvScaleY);
        xess_d3d12_execute_params_t p = {}; p.pColorTexture = colour_.Get(); p.pDepthTexture = depth_.Get(); p.pVelocityTexture = in.motion; p.pOutputTexture = output_.Get();
        p.jitterOffsetX = in.jitterX; p.jitterOffsetY = in.jitterY; p.exposureScale = 1; p.resetHistory = in.reset; p.inputWidth = in.renderW; p.inputHeight = in.renderH;
        code = (int)xess.xessD3D12Execute(c, list, &p);
    }
#endif
    (void)camera;
    Barrier(list, output_.Get(), kWrite, kRead);
    if (code < 0 || (kind_ == kFsr && code)) { snprintf(why_, sizeof why_, "%s failed (code %d)", name_, code); return false; }
    Convert(list, output_.Get(), nullptr, in.output, nullptr, in.outW, in.outH, 1u | linear);
    return true;
}

}
