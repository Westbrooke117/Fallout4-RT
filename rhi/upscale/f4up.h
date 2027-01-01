// Upscalers of other makers in the place of DLSS Super Resolution (F4RHI_UPSCALER=fsr | xess; docs\port\upscalers.md):
// AMD FSR (FidelityFX SDK 2.x, its signed DLLs) and Intel XeSS. Direct3D 12 only (native mode).
// Both run on cards of every maker: FSR picks its machine-learning model where the card has one and version 3.1 elsewhere;
// XeSS uses its own path on Intel's cards and a general one (shader model 6.4) elsewhere.
// The makers' DLLs are loaded at run time from beside the executable and are never committed; a missing one means
// "not available", said in the log. Built without an SDK (F4UP_FSR / F4UP_XESS not defined) the same.
//
// A frame, on one command list:
//     if (!up.Fits(in)) { wait for the queue; up.Ensure(in); }
//     up.Evaluate(list, in, camera);     // inputs readable, in.output in UNORDERED_ACCESS; heap and root signature are not kept
#pragma once
#include "../dlss/f4dlss_inputs.h"
#include <wrl/client.h>

namespace f4up {

enum Kind { kDlss = 0, kFsr = 1, kXess = 2 };
struct Camera { float nearZ = 15, farZ = 353840, fovY = 1.0f; };   // game units, radians: FSR rebuilds distances from the depth with them
// What a mode renders at (0 native, 1 quality, 2 balanced, 3 performance): both makers name the same ratios, 1.5, 1.7 and 2 a side.
void RenderSize(int mode, UINT outW, UINT outH, unsigned* w, unsigned* h);

class Upscaler {
public:
    typedef void (*LogFn)(const char* line);
    bool Init(ID3D12Device* device, Kind kind, LogFn log);   // loads the maker's DLL and asks whether it runs on this card; false: Why()
    const char* Why() const { return why_; }
    const char* Name() const { return name_; }               // "FSR 3.1.6" once made, before that "FSR"
    bool Fits(const f4dlss::Inputs& in) const { return made_ && f4dlss::KeyOf(in, false) == key_ && hdrSignal_ == (in.rrHeadroom > 1); }
    bool Ensure(const f4dlss::Inputs& in);                   // the graphics card must be done with every list that used the old one
    bool Evaluate(ID3D12GraphicsCommandList* list, const f4dlss::Inputs& in, const Camera& camera);
    void Release();                                          // the graphics card must be idle
    unsigned long long VramBytes() const { return vram_; }   // what the maker's library says it holds
    void SetSharpness(float s) { sharpness_ = s; }           // FSR's own sharpening pass, 0 (off) .. 1

private:
    void Say(const char* fmt, ...);
    bool Texture(Microsoft::WRL::ComPtr<ID3D12Resource>& t, UINT w, UINT h, DXGI_FORMAT f);
    void Convert(ID3D12GraphicsCommandList* list, ID3D12Resource* colour, ID3D12Resource* depth, ID3D12Resource* outColour, ID3D12Resource* outDepth, UINT w, UINT h, UINT flags);
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> colour_, depth_, output_;   // linear colour and plain depth at render size, linear picture at output size
    UINT inc_ = 0, set_ = 0;
    Kind kind_ = kDlss; bool ready_ = false, made_ = false, hdrSignal_ = false;
    f4dlss::FeatureKey key_ = {};
    void* context_ = nullptr; unsigned long long fsrVersion_ = 0;   // F4RHI_FSR_VERSION: the version asked for (0: AMD's library picks)
    unsigned long long vram_ = 0; float sharpness_ = 0;
    char why_[200] = "not initialised", name_[64] = "";
    LogFn log_ = nullptr;
};

}
