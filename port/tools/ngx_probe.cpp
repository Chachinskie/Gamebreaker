// Standalone NGX SDK smoke test; does not modify the game or its saves.
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <cstdio>
#include "nvsdk_ngx.h"
#include "nvsdk_ngx_params.h"
#include "nvsdk_ngx_helpers_d3d.h"
#include <wrl/client.h>
#include <vector>

// Exercise the actual inference path on a synthetic static image. Zero motion
// is valid here only because the test image is stationary, not for gameplay.
static bool test_quality(ID3D11Device *device, ID3D11DeviceContext *context,
                         NVSDK_NGX_Parameter *params)
{
    using Microsoft::WRL::ComPtr;
    constexpr UINT w = 2560, h = 1440, ow = 3840, oh = 2160;
    NVSDK_NGX_DLSS_Create_Params create = {};
    create.Feature.InWidth = w;
    create.Feature.InHeight = h;
    create.Feature.InTargetWidth = ow;
    create.Feature.InTargetHeight = oh;
    create.Feature.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_MaxQuality;
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                  NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    NVSDK_NGX_Handle *handle = nullptr;
    auto result = NGX_D3D11_CREATE_DLSS_EXT(context, &handle, params, &create);
    std::printf("DLSS Quality feature (2560x1440 -> 3840x2160): 0x%08X\n",
                (unsigned)result);
    if (NVSDK_NGX_FAILED(result) || !handle)
        return false;

    auto texture = [&](UINT tw, UINT th, DXGI_FORMAT format, UINT bind,
                       const void *data, ID3D11Texture2D **out) -> bool {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = tw; td.Height = th; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = format; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = bind;
        D3D11_SUBRESOURCE_DATA initial = {};
        initial.pSysMem = data; initial.SysMemPitch = tw * 4;
        HRESULT hr = device->CreateTexture2D(&td, data ? &initial : nullptr, out);
        if (FAILED(hr))
            std::printf("Test texture format %u failed: 0x%08X\n",
                        (unsigned)format, (unsigned)hr);
        return SUCCEEDED(hr);
    };
    std::vector<unsigned> pixels(size_t(w) * h, 0xff4080c0u);
    std::vector<float> depth_values(size_t(w) * h, 0.5f);
    std::vector<unsigned> motion_values(size_t(w) * h, 0u);
    ComPtr<ID3D11Texture2D> color, depth, motion, output;
    bool ok = texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                      pixels.data(), color.GetAddressOf()) &&
              texture(w, h, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE,
                      depth_values.data(), depth.GetAddressOf()) &&
              texture(w, h, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE,
                      motion_values.data(), motion.GetAddressOf()) &&
              texture(ow, oh, DXGI_FORMAT_R8G8B8A8_UNORM,
                      D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
                      nullptr, output.GetAddressOf());
    if (ok) {
        NVSDK_NGX_D3D11_DLSS_Eval_Params eval = {};
        eval.Feature.pInColor = color.Get();
        eval.Feature.pInOutput = output.Get();
        eval.pInDepth = depth.Get();
        eval.pInMotionVectors = motion.Get();
        eval.InRenderSubrectDimensions.Width = w;
        eval.InRenderSubrectDimensions.Height = h;
        eval.InReset = 1;
        eval.InMVScaleX = eval.InMVScaleY = 1.0f;
        eval.InPreExposure = eval.InExposureScale = 1.0f;
        eval.InFrameTimeDeltaInMsec = 1000.0f / 120.0f;
        result = NGX_D3D11_EVALUATE_DLSS_EXT(context, handle, params, &eval);
        std::printf("DLSS synthetic frame evaluation: 0x%08X\n", (unsigned)result);
        ok = NVSDK_NGX_SUCCEED(result);
        if (ok) {
            D3D11_TEXTURE2D_DESC td = {};
            output->GetDesc(&td);
            td.BindFlags = 0;
            td.Usage = D3D11_USAGE_STAGING;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> readback;
            HRESULT hr = device->CreateTexture2D(&td, nullptr, readback.GetAddressOf());
            if (SUCCEEDED(hr)) {
                context->CopyResource(readback.Get(), output.Get());
                D3D11_MAPPED_SUBRESOURCE mapped = {};
                hr = context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped);
                if (SUCCEEDED(hr)) {
                    const unsigned *row = reinterpret_cast<const unsigned *>(
                        static_cast<const unsigned char *>(mapped.pData) + (oh / 2) * mapped.RowPitch);
                    unsigned pixel = row[ow / 2];
                    std::printf("DLSS 4K output center pixel: 0x%08X\n", pixel);
                    context->Unmap(readback.Get(), 0);
                    ok = (pixel & 0x00ffffffu) != 0;
                }
            }
            if (FAILED(hr)) {
                std::printf("DLSS output readback failed: 0x%08X\n", (unsigned)hr);
                ok = false;
            }
        }
    }
    NVSDK_NGX_D3D11_ReleaseFeature(handle);
    return ok;
}

int main()
{
    IDXGIFactory1 *factory = nullptr;
    IDXGIAdapter1 *adapter = nullptr;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory);
    if (FAILED(hr)) {
        std::printf("DXGI factory failed: 0x%08X\n", (unsigned)hr);
        return 1;
    }
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 desc = {};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && desc.VendorId == 0x10DE &&
            !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            std::printf("GPU: %ls\n", desc.Description);
            break;
        }
        adapter->Release();
        adapter = nullptr;
    }
    factory->Release();
    if (!adapter) {
        std::printf("No NVIDIA hardware adapter found.\n");
        return 1;
    }
    hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                           nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    adapter->Release();
    if (FAILED(hr)) {
        std::printf("D3D11 device failed: 0x%08X\n", (unsigned)hr);
        return 1;
    }
    // Local project identifier, not an NVIDIA-issued application ID.
    auto result = NVSDK_NGX_D3D11_Init_with_ProjectID(
        "d6eb52a4-76be-44d5-88a2-ccfd28416f28", NVSDK_NGX_ENGINE_TYPE_CUSTOM,
        "Gamebreaker-Remaster-0.1", L".", device);
    std::printf("NGX initialization: 0x%08X\n", (unsigned)result);
    int exit_code = 1;
    if (NVSDK_NGX_SUCCEED(result)) {
        NVSDK_NGX_Parameter *params = nullptr;
        result = NVSDK_NGX_D3D11_GetCapabilityParameters(&params);
        std::printf("NGX capability query: 0x%08X\n", (unsigned)result);
        if (NVSDK_NGX_SUCCEED(result) && params) {
            int available = 0;
            result = params->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
            std::printf("DLSS Super Resolution available: %d (result 0x%08X)\n",
                        available, (unsigned)result);
            exit_code = NVSDK_NGX_SUCCEED(result) && available &&
                        test_quality(device, context, params) ? 0 : 1;
            NVSDK_NGX_D3D11_DestroyParameters(params);
        }
        NVSDK_NGX_D3D11_Shutdown1(device);
    }
    context->Release();
    device->Release();
    return exit_code;
}
