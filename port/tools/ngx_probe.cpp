// Standalone NGX SDK smoke test; does not modify the game or its saves.
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <cstdio>
#include "nvsdk_ngx.h"
#include "nvsdk_ngx_params.h"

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
            std::wprintf(L"GPU: %ls\n", desc.Description);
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
            exit_code = NVSDK_NGX_SUCCEED(result) && available ? 0 : 1;
            NVSDK_NGX_D3D11_DestroyParameters(params);
        }
        NVSDK_NGX_D3D11_Shutdown1(device);
    }
    context->Release();
    device->Release();
    return exit_code;
}
