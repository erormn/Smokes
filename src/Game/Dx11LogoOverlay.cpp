#include "Game/Dx11LogoOverlay.hpp"

#include "Common/Logo.hpp"
#include "Core/ScopedHook.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>

namespace Smokes::Game {

namespace {

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

struct QuadConstants {
    float LeftNdc;
    float TopNdc;
    float RightNdc;
    float BottomNdc;
    float Alpha;
    float Pad[3];
};

constexpr const char* kOverlayHlsl = R"(
cbuffer QuadCB : register(b0) {
    float4 RectNdc; // x=left, y=top, z=right, w=bottom
    float Alpha;
    float3 Pad;
};
struct VSOut {
    float4 Pos : SV_POSITION;
    float2 Uv  : TEXCOORD0;
};
VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id & 1) ? 1.0 : 0.0, (id & 2) ? 1.0 : 0.0);
    float x = lerp(RectNdc.x, RectNdc.z, uv.x);
    float y = lerp(RectNdc.y, RectNdc.w, uv.y);
    o.Pos = float4(x, y, 0.0, 1.0);
    o.Uv = uv;
    return o;
}
Texture2D LogoTex : register(t0);
SamplerState LogoSamp : register(s0);
float4 PSMain(VSOut i) : SV_TARGET {
    float4 c = LogoTex.Sample(LogoSamp, i.Uv);
    c.a *= Alpha;
    return c;
}
)";

Core::ScopedHook g_PresentHook;
Core::ScopedHook g_ResizeHook;
std::atomic<bool> g_Active{false};
std::atomic<bool> g_InPresent{false};
std::chrono::steady_clock::time_point g_StartTime{};
float g_DisplaySeconds = 5.0f;

ID3D11Device* g_Device = nullptr;
ID3D11DeviceContext* g_Context = nullptr;
ID3D11RenderTargetView* g_Rtv = nullptr;
ID3D11VertexShader* g_Vs = nullptr;
ID3D11PixelShader* g_Ps = nullptr;
ID3D11Buffer* g_Cb = nullptr;
ID3D11ShaderResourceView* g_LogoSrv = nullptr;
ID3D11SamplerState* g_Sampler = nullptr;
ID3D11BlendState* g_Blend = nullptr;
ID3D11RasterizerState* g_Rast = nullptr;
ID3D11DepthStencilState* g_Depth = nullptr;
UINT g_Width = 0;
UINT g_Height = 0;

template <typename T> void SafeRelease(T*& Ptr) noexcept {
    if (Ptr != nullptr) {
        Ptr->Release();
        Ptr = nullptr;
    }
}

void ReleaseRenderTarget() noexcept {
    SafeRelease(g_Rtv);
    g_Width = 0;
    g_Height = 0;
}

void ReleaseAllResources() noexcept {
    ReleaseRenderTarget();
    SafeRelease(g_Depth);
    SafeRelease(g_Rast);
    SafeRelease(g_Blend);
    SafeRelease(g_Sampler);
    SafeRelease(g_LogoSrv);
    SafeRelease(g_Cb);
    SafeRelease(g_Ps);
    SafeRelease(g_Vs);
    SafeRelease(g_Context);
    SafeRelease(g_Device);
}

bool EnsureRenderTarget(IDXGISwapChain* SwapChain) noexcept {
    if (g_Rtv != nullptr) {
        return true;
    }
    ID3D11Texture2D* BackBuffer = nullptr;
    if (FAILED(SwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                    reinterpret_cast<void**>(&BackBuffer))) ||
        BackBuffer == nullptr) {
        return false;
    }
    D3D11_TEXTURE2D_DESC BbDesc{};
    BackBuffer->GetDesc(&BbDesc);
    g_Width = BbDesc.Width;
    g_Height = BbDesc.Height;
    const HRESULT Hr = g_Device->CreateRenderTargetView(BackBuffer, nullptr, &g_Rtv);
    BackBuffer->Release();
    return SUCCEEDED(Hr) && g_Rtv != nullptr;
}

bool InitDeviceResources(IDXGISwapChain* SwapChain) noexcept {
    if (g_Device != nullptr) {
        return EnsureRenderTarget(SwapChain);
    }
    if (FAILED(SwapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_Device))) ||
        g_Device == nullptr) {
        return false;
    }
    g_Device->GetImmediateContext(&g_Context);
    if (g_Context == nullptr) {
        ReleaseAllResources();
        return false;
    }

    ID3DBlob* VsBlob = nullptr;
    ID3DBlob* PsBlob = nullptr;
    if (FAILED(::D3DCompile(kOverlayHlsl, std::strlen(kOverlayHlsl), nullptr, nullptr, nullptr,
                            "VSMain", "vs_4_0", 0, 0, &VsBlob, nullptr)) ||
        FAILED(::D3DCompile(kOverlayHlsl, std::strlen(kOverlayHlsl), nullptr, nullptr, nullptr,
                            "PSMain", "ps_4_0", 0, 0, &PsBlob, nullptr))) {
        SafeRelease(VsBlob);
        SafeRelease(PsBlob);
        ReleaseAllResources();
        return false;
    }
    const HRESULT HrVs = g_Device->CreateVertexShader(VsBlob->GetBufferPointer(),
                                                      VsBlob->GetBufferSize(), nullptr, &g_Vs);
    const HRESULT HrPs = g_Device->CreatePixelShader(PsBlob->GetBufferPointer(),
                                                     PsBlob->GetBufferSize(), nullptr, &g_Ps);
    SafeRelease(VsBlob);
    SafeRelease(PsBlob);
    if (FAILED(HrVs) || FAILED(HrPs)) {
        ReleaseAllResources();
        return false;
    }

    D3D11_BUFFER_DESC CbDesc{};
    CbDesc.ByteWidth = sizeof(QuadConstants);
    CbDesc.Usage = D3D11_USAGE_DYNAMIC;
    CbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    CbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_Device->CreateBuffer(&CbDesc, nullptr, &g_Cb))) {
        ReleaseAllResources();
        return false;
    }

    D3D11_TEXTURE2D_DESC TexDesc{};
    TexDesc.Width = Assets::kSmokeFishLogoWidth;
    TexDesc.Height = Assets::kSmokeFishLogoHeight;
    TexDesc.MipLevels = 1;
    TexDesc.ArraySize = 1;
    TexDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    TexDesc.SampleDesc.Count = 1;
    TexDesc.Usage = D3D11_USAGE_IMMUTABLE;
    TexDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA InitData{};
    InitData.pSysMem = Assets::kSmokeFishLogoRgba;
    InitData.SysMemPitch = Assets::kSmokeFishLogoWidth * 4u;

    ID3D11Texture2D* LogoTex = nullptr;
    if (FAILED(g_Device->CreateTexture2D(&TexDesc, &InitData, &LogoTex)) || LogoTex == nullptr) {
        ReleaseAllResources();
        return false;
    }
    const HRESULT HrSrv = g_Device->CreateShaderResourceView(LogoTex, nullptr, &g_LogoSrv);
    LogoTex->Release();
    if (FAILED(HrSrv)) {
        ReleaseAllResources();
        return false;
    }

    D3D11_SAMPLER_DESC SampDesc{};
    SampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    SampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    SampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    SampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(g_Device->CreateSamplerState(&SampDesc, &g_Sampler))) {
        ReleaseAllResources();
        return false;
    }

    D3D11_BLEND_DESC BlendDesc{};
    BlendDesc.RenderTarget[0].BlendEnable = TRUE;
    BlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    BlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    BlendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    BlendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    BlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    BlendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    BlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(g_Device->CreateBlendState(&BlendDesc, &g_Blend))) {
        ReleaseAllResources();
        return false;
    }

    D3D11_RASTERIZER_DESC RastDesc{};
    RastDesc.FillMode = D3D11_FILL_SOLID;
    RastDesc.CullMode = D3D11_CULL_NONE;
    RastDesc.DepthClipEnable = FALSE;
    if (FAILED(g_Device->CreateRasterizerState(&RastDesc, &g_Rast))) {
        ReleaseAllResources();
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC DepthDesc{};
    DepthDesc.DepthEnable = FALSE;
    DepthDesc.StencilEnable = FALSE;
    if (FAILED(g_Device->CreateDepthStencilState(&DepthDesc, &g_Depth))) {
        ReleaseAllResources();
        return false;
    }

    return EnsureRenderTarget(SwapChain);
}

void DrawLogoQuad(float Alpha) noexcept {
    if (g_Context == nullptr || g_Rtv == nullptr || g_Width == 0 || g_Height == 0) {
        return;
    }

    // Save minimal DX11 state touched by our single quad draw.
    ID3D11RenderTargetView* PrevRtv = nullptr;
    ID3D11DepthStencilView* PrevDsv = nullptr;
    g_Context->OMGetRenderTargets(1, &PrevRtv, &PrevDsv);

    ID3D11BlendState* PrevBlend = nullptr;
    float PrevBlendFactor[4]{};
    UINT PrevSampleMask = 0;
    g_Context->OMGetBlendState(&PrevBlend, PrevBlendFactor, &PrevSampleMask);

    ID3D11DepthStencilState* PrevDepth = nullptr;
    UINT PrevStencilRef = 0;
    g_Context->OMGetDepthStencilState(&PrevDepth, &PrevStencilRef);

    ID3D11RasterizerState* PrevRast = nullptr;
    g_Context->RSGetState(&PrevRast);

    UINT NumViewports = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_VIEWPORT PrevViewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    g_Context->RSGetViewports(&NumViewports, PrevViewports);

    D3D11_PRIMITIVE_TOPOLOGY PrevTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    g_Context->IAGetPrimitiveTopology(&PrevTopo);

    ID3D11VertexShader* PrevVs = nullptr;
    ID3D11PixelShader* PrevPs = nullptr;
    g_Context->VSGetShader(&PrevVs, nullptr, nullptr);
    g_Context->PSGetShader(&PrevPs, nullptr, nullptr);

    ID3D11Buffer* PrevVsCb = nullptr;
    ID3D11Buffer* PrevPsCb = nullptr;
    ID3D11ShaderResourceView* PrevSrv = nullptr;
    ID3D11SamplerState* PrevSamp = nullptr;
    g_Context->VSGetConstantBuffers(0, 1, &PrevVsCb);
    g_Context->PSGetConstantBuffers(0, 1, &PrevPsCb);
    g_Context->PSGetShaderResources(0, 1, &PrevSrv);
    g_Context->PSGetSamplers(0, 1, &PrevSamp);

    // Update quad rect: 52x52 px top-left badge at (16, 16).
    const float W = static_cast<float>(g_Width);
    const float H = static_cast<float>(g_Height);
    constexpr float kMargin = 16.0f;
    constexpr float kSize = 52.0f;
    D3D11_MAPPED_SUBRESOURCE Mapped{};
    if (SUCCEEDED(g_Context->Map(g_Cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &Mapped))) {
        auto* Cb = static_cast<QuadConstants*>(Mapped.pData);
        Cb->LeftNdc = (kMargin / W) * 2.0f - 1.0f;
        Cb->RightNdc = ((kMargin + kSize) / W) * 2.0f - 1.0f;
        Cb->TopNdc = 1.0f - (kMargin / H) * 2.0f;
        Cb->BottomNdc = 1.0f - ((kMargin + kSize) / H) * 2.0f;
        Cb->Alpha = Alpha;
        g_Context->Unmap(g_Cb, 0);
    }

    D3D11_VIEWPORT Vp{};
    Vp.Width = W;
    Vp.Height = H;
    Vp.MinDepth = 0.0f;
    Vp.MaxDepth = 1.0f;

    g_Context->OMSetRenderTargets(1, &g_Rtv, nullptr);
    const float ZeroFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    g_Context->OMSetBlendState(g_Blend, ZeroFactor, 0xFFFFFFFFu);
    g_Context->OMSetDepthStencilState(g_Depth, 0);
    g_Context->RSSetState(g_Rast);
    g_Context->RSSetViewports(1, &Vp);
    g_Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_Context->VSSetShader(g_Vs, nullptr, 0);
    g_Context->PSSetShader(g_Ps, nullptr, 0);
    g_Context->VSSetConstantBuffers(0, 1, &g_Cb);
    g_Context->PSSetConstantBuffers(0, 1, &g_Cb);
    g_Context->PSSetShaderResources(0, 1, &g_LogoSrv);
    g_Context->PSSetSamplers(0, 1, &g_Sampler);
    g_Context->Draw(4, 0);

    // Restore CS2 state cleanly.
    g_Context->OMSetRenderTargets(1, &PrevRtv, PrevDsv);
    g_Context->OMSetBlendState(PrevBlend, PrevBlendFactor, PrevSampleMask);
    g_Context->OMSetDepthStencilState(PrevDepth, PrevStencilRef);
    g_Context->RSSetState(PrevRast);
    g_Context->RSSetViewports(NumViewports, PrevViewports);
    g_Context->IASetPrimitiveTopology(PrevTopo);
    g_Context->VSSetShader(PrevVs, nullptr, 0);
    g_Context->PSSetShader(PrevPs, nullptr, 0);
    g_Context->VSSetConstantBuffers(0, 1, &PrevVsCb);
    g_Context->PSSetConstantBuffers(0, 1, &PrevPsCb);
    g_Context->PSSetShaderResources(0, 1, &PrevSrv);
    g_Context->PSSetSamplers(0, 1, &PrevSamp);

    SafeRelease(PrevSamp);
    SafeRelease(PrevSrv);
    SafeRelease(PrevPsCb);
    SafeRelease(PrevVsCb);
    SafeRelease(PrevPs);
    SafeRelease(PrevVs);
    SafeRelease(PrevRast);
    SafeRelease(PrevDepth);
    SafeRelease(PrevBlend);
    SafeRelease(PrevDsv);
    SafeRelease(PrevRtv);
}

HRESULT __stdcall PresentDetour(IDXGISwapChain* SwapChain, UINT SyncInterval, UINT Flags) {
    auto* Orig = g_PresentHook.GetOriginal<PresentFn>();
    if (!g_Active.load(std::memory_order_acquire) || SwapChain == nullptr) {
        return (Orig != nullptr) ? Orig(SwapChain, SyncInterval, Flags) : S_OK;
    }

    const float Elapsed =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - g_StartTime).count();
    if (Elapsed > g_DisplaySeconds) {
        g_Active.store(false, std::memory_order_release);
        return (Orig != nullptr) ? Orig(SwapChain, SyncInterval, Flags) : S_OK;
    }

    g_InPresent.store(true, std::memory_order_release);
    if (InitDeviceResources(SwapChain)) {
        float Alpha = 1.0f;
        if (Elapsed < 0.25f) {
            Alpha = std::clamp(Elapsed / 0.25f, 0.0f, 1.0f);
        } else if (Elapsed > g_DisplaySeconds - 0.6f) {
            Alpha = std::clamp((g_DisplaySeconds - Elapsed) / 0.6f, 0.0f, 1.0f);
        }
        DrawLogoQuad(Alpha);
    }
    g_InPresent.store(false, std::memory_order_release);

    return (Orig != nullptr) ? Orig(SwapChain, SyncInterval, Flags) : S_OK;
}

HRESULT __stdcall ResizeBuffersDetour(IDXGISwapChain* SwapChain, UINT BufferCount, UINT Width,
                                      UINT Height, DXGI_FORMAT NewFormat, UINT Flags) {
    ReleaseRenderTarget();
    auto* Orig = g_ResizeHook.GetOriginal<ResizeBuffersFn>();
    return (Orig != nullptr) ? Orig(SwapChain, BufferCount, Width, Height, NewFormat, Flags) : S_OK;
}

} // namespace

bool Dx11LogoOverlay::Install(float DisplaySeconds) noexcept {
    if (m_Installed) {
        return true;
    }

    // Create a tiny dummy DX11 swapchain on a hidden window just to read Present/ResizeBuffers
    // vtable slots.
    HWND DummyWnd = ::CreateWindowExA(0, "STATIC", "", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr,
                                      nullptr, nullptr);
    if (DummyWnd == nullptr) {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC Sd{};
    Sd.BufferCount = 1;
    Sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Sd.OutputWindow = DummyWnd;
    Sd.SampleDesc.Count = 1;
    Sd.Windowed = TRUE;
    Sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* DummySc = nullptr;
    ID3D11Device* DummyDev = nullptr;
    ID3D11DeviceContext* DummyCtx = nullptr;
    D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_11_0;

    const HRESULT Hr = ::D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                                       0, &Level, 1, D3D11_SDK_VERSION, &Sd,
                                                       &DummySc, &DummyDev, nullptr, &DummyCtx);
    if (FAILED(Hr) || DummySc == nullptr) {
        ::DestroyWindow(DummyWnd);
        return false;
    }

    void** VTable = *reinterpret_cast<void***>(DummySc);
    void* PresentAddr = VTable[8];
    void* ResizeAddr = VTable[13];

    SafeRelease(DummyCtx);
    SafeRelease(DummyDev);
    SafeRelease(DummySc);
    ::DestroyWindow(DummyWnd);

    g_DisplaySeconds = DisplaySeconds;
    g_StartTime = std::chrono::steady_clock::now();
    g_Active.store(true, std::memory_order_release);

    const bool OkPresent =
        g_PresentHook.Install(PresentAddr, reinterpret_cast<void*>(&PresentDetour));
    const bool OkResize =
        g_ResizeHook.Install(ResizeAddr, reinterpret_cast<void*>(&ResizeBuffersDetour));
    if (!OkPresent || !OkResize) {
        g_Active.store(false, std::memory_order_release);
        g_ResizeHook.Reset();
        g_PresentHook.Reset();
        return false;
    }

    m_Installed = true;
    return true;
}

void Dx11LogoOverlay::Uninstall() noexcept {
    if (!m_Installed) {
        return;
    }
    g_Active.store(false, std::memory_order_release);
    g_ResizeHook.Reset();
    g_PresentHook.Reset();
    for (int I = 0; I < 20 && g_InPresent.load(std::memory_order_acquire); ++I) {
        ::Sleep(5);
    }
    ::Sleep(20);
    ReleaseAllResources();
    m_Installed = false;
}

} // namespace Smokes::Game
