// Optional MSVC-built bridge for the Clang-built Gamebreaker renderer.
// One-shot live frame diagnostic only: no output is displayed, no temporal
// history is retained, and zero motion is used solely to test the API path.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <new>
#include <wrl/client.h>
#include "nvsdk_ngx.h"
#include "nvsdk_ngx_params.h"
#include "nvsdk_ngx_helpers_d3d.h"

using Microsoft::WRL::ComPtr;
static const char shader[] =
    "Texture2D<float4> src : register(t0);"
    "Texture2D<float> z : register(t1);"
    "RWTexture2D<float4> color : register(u0);"
    "RWTexture2D<float> depth : register(u1);"
    "[numthreads(16,16,1)] void main(uint3 p:SV_DispatchThreadID){"
    "uint w,h; color.GetDimensions(w,h); if(p.x>=w||p.y>=h)return;"
    "color[p.xy]=src.Load(int3(p.xy,0)); depth[p.xy]=z.Load(int3(p.xy,0));}";

extern "C" __declspec(dllexport) int gb_ngx_live_probe(
    ID3D11Device *dev, ID3D11DeviceContext *ctx,
    ID3D11ShaderResourceView *color_source, ID3D11ShaderResourceView *depth_source,
    const wchar_t *data_path, char *message, unsigned capacity)
{
    constexpr UINT w=2560,h=1440,ow=3840,oh=2160;
    const auto report = [&](const char *stage, unsigned result) {
        std::snprintf(message, capacity, "%s: 0x%08X", stage, result);
        return 0;
    };
    if (!dev || !ctx || !color_source || !depth_source)
        return report("missing live frame input", 0);
    ComPtr<ID3D11Texture2D> color, depth, motion, output;
    ComPtr<ID3D11UnorderedAccessView> color_uav, depth_uav, motion_uav;
    auto make = [&](UINT tw, UINT th, DXGI_FORMAT fmt, ID3D11Texture2D **out) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width=tw; td.Height=th; td.MipLevels=1; td.ArraySize=1;
        td.Format=fmt; td.SampleDesc.Count=1;
        td.BindFlags=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        return dev->CreateTexture2D(&td,nullptr,out);
    };
    HRESULT hr;
    if (FAILED(hr=make(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,color.GetAddressOf())) ||
        FAILED(hr=make(w,h,DXGI_FORMAT_R32_FLOAT,depth.GetAddressOf())) ||
        FAILED(hr=make(w,h,DXGI_FORMAT_R16G16_FLOAT,motion.GetAddressOf())) ||
        FAILED(hr=make(ow,oh,DXGI_FORMAT_R8G8B8A8_UNORM,output.GetAddressOf())) ||
        FAILED(hr=dev->CreateUnorderedAccessView(color.Get(),nullptr,color_uav.GetAddressOf())) ||
        FAILED(hr=dev->CreateUnorderedAccessView(depth.Get(),nullptr,depth_uav.GetAddressOf())) ||
        FAILED(hr=dev->CreateUnorderedAccessView(motion.Get(),nullptr,motion_uav.GetAddressOf())))
        return report("live frame texture allocation failed", (unsigned)hr);
    ComPtr<ID3DBlob> code, errors;
    hr=D3DCompile(shader,sizeof shader-1,nullptr,nullptr,nullptr,"main","cs_5_0",
                  D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),errors.GetAddressOf());
    if (FAILED(hr)) return report("conversion shader compilation failed",(unsigned)hr);
    ComPtr<ID3D11ComputeShader> cs;
    hr=dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,cs.GetAddressOf());
    if (FAILED(hr)) return report("conversion shader creation failed",(unsigned)hr);
    ID3D11ShaderResourceView *inputs[]={color_source,depth_source};
    ID3D11UnorderedAccessView *outputs[]={color_uav.Get(),depth_uav.Get()};
    ID3D11ShaderResourceView *no_inputs[2]={};
    ID3D11UnorderedAccessView *no_outputs[2]={};
    const float zero[4]={};
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    ctx->CSSetShader(cs.Get(),nullptr,0);
    ctx->CSSetShaderResources(0,2,inputs);
    ctx->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
    ctx->Dispatch((w+15)/16,(h+15)/16,1);
    ctx->CSSetShaderResources(0,2,no_inputs);
    ctx->CSSetUnorderedAccessViews(0,2,no_outputs,nullptr);
    ctx->CSSetShader(nullptr,nullptr,0);
    ctx->ClearUnorderedAccessViewFloat(motion_uav.Get(),zero);

    auto result=NVSDK_NGX_D3D11_Init_with_ProjectID(
        "d6eb52a4-76be-44d5-88a2-ccfd28416f28",NVSDK_NGX_ENGINE_TYPE_CUSTOM,
        "Gamebreaker-Remaster-0.1",data_path,dev);
    if (NVSDK_NGX_FAILED(result)) return report("NGX live init failed",(unsigned)result);
    NVSDK_NGX_Parameter *params=nullptr;
    NVSDK_NGX_Handle *handle=nullptr;
    int ok=0;
    do {
        result=NVSDK_NGX_D3D11_GetCapabilityParameters(&params);
        if (NVSDK_NGX_FAILED(result) || !params) {
            report("NGX live capability query failed",(unsigned)result); break;
        }
        NVSDK_NGX_DLSS_Create_Params create={};
        create.Feature.InWidth=w; create.Feature.InHeight=h;
        create.Feature.InTargetWidth=ow; create.Feature.InTargetHeight=oh;
        create.Feature.InPerfQualityValue=NVSDK_NGX_PerfQuality_Value_MaxQuality;
        create.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                    NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        result=NGX_D3D11_CREATE_DLSS_EXT(ctx,&handle,params,&create);
        if (NVSDK_NGX_FAILED(result) || !handle) {
            report("DLSS live feature creation failed",(unsigned)result); break;
        }
        NVSDK_NGX_D3D11_DLSS_Eval_Params eval={};
        eval.Feature.pInColor=color.Get(); eval.Feature.pInOutput=output.Get();
        eval.pInDepth=depth.Get(); eval.pInMotionVectors=motion.Get();
        eval.InRenderSubrectDimensions.Width=w; eval.InRenderSubrectDimensions.Height=h;
        eval.InReset=1; eval.InMVScaleX=eval.InMVScaleY=1.0f;
        eval.InPreExposure=eval.InExposureScale=1.0f;
        eval.InFrameTimeDeltaInMsec=1000.0f/120.0f;
        result=NGX_D3D11_EVALUATE_DLSS_EXT(ctx,handle,params,&eval);
        if (NVSDK_NGX_FAILED(result)) {
            report("DLSS live evaluation failed",(unsigned)result); break;
        }
        // Synchronize and verify that an actual output pixel can be read.
        D3D11_TEXTURE2D_DESC td={};
        output->GetDesc(&td); td.BindFlags=0; td.Usage=D3D11_USAGE_STAGING;
        td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> readback;
        hr=dev->CreateTexture2D(&td,nullptr,readback.GetAddressOf());
        if (FAILED(hr)) { report("live output staging failed",(unsigned)hr); break; }
        ctx->CopyResource(readback.Get(),output.Get());
        D3D11_MAPPED_SUBRESOURCE map={};
        hr=ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&map);
        if (FAILED(hr)) { report("live output readback failed",(unsigned)hr); break; }
        const unsigned *row=reinterpret_cast<const unsigned *>(
            static_cast<const unsigned char *>(map.pData)+(oh/2)*map.RowPitch);
        unsigned pixel=row[ow/2];
        ctx->Unmap(readback.Get(),0);
        std::snprintf(message,capacity,"DLSS live frame evaluation: 0x%08X; 4K center pixel: 0x%08X",
                      (unsigned)result,pixel);
        ok=1;
    } while(false);
    if (handle) NVSDK_NGX_D3D11_ReleaseFeature(handle);
    if (params) NVSDK_NGX_D3D11_DestroyParameters(params);
    NVSDK_NGX_D3D11_Shutdown1(dev);
    return ok;
}

// Experimental persistent presentation path. Zero vectors and per-frame
// history reset intentionally avoid accumulating invalid temporal history.
// Resources are process-lifetime objects; never tear NGX down under DLL loader lock.
struct PresentState {
    ComPtr<ID3D11Texture2D> color, depth, motion, output;
    ComPtr<ID3D11UnorderedAccessView> color_uav, depth_uav, motion_uav;
    ComPtr<ID3D11ShaderResourceView> output_srv;
    ComPtr<ID3D11ComputeShader> cs;
    NVSDK_NGX_Parameter *params=nullptr;
    NVSDK_NGX_Handle *handle=nullptr;
    bool initialized=false;
};
static PresentState *presentation=nullptr;
extern "C" __declspec(dllexport) ID3D11ShaderResourceView *gb_ngx_present_reset(
    ID3D11Device *dev, ID3D11DeviceContext *ctx,
    ID3D11ShaderResourceView *color_source, ID3D11ShaderResourceView *depth_source,
    const wchar_t *data_path, char *message, unsigned capacity)
{
    constexpr UINT w=2560,h=1440,ow=3840,oh=2160;
    const auto fail = [&](const char *stage, unsigned code) -> ID3D11ShaderResourceView * {
        std::snprintf(message,capacity,"%s: 0x%08X",stage,code);
        return nullptr;
    };
    if (!presentation) {
        presentation=new (std::nothrow) PresentState();
        if (!presentation) return fail("allocation failed",0);
    }
    auto &p=*presentation;
    // The caller disables this path permanently on any failure.
    if (!p.initialized) {
        auto make = [&](UINT tw, UINT th, DXGI_FORMAT fmt, ID3D11Texture2D **out) {
            D3D11_TEXTURE2D_DESC td={};
            td.Width=tw; td.Height=th; td.MipLevels=1; td.ArraySize=1;
            td.Format=fmt; td.SampleDesc.Count=1;
            td.BindFlags=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            return dev->CreateTexture2D(&td,nullptr,out);
        };
        HRESULT hr;
        if (FAILED(hr=make(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,p.color.GetAddressOf())) ||
            FAILED(hr=make(w,h,DXGI_FORMAT_R32_FLOAT,p.depth.GetAddressOf())) ||
            FAILED(hr=make(w,h,DXGI_FORMAT_R16G16_FLOAT,p.motion.GetAddressOf())) ||
            FAILED(hr=make(ow,oh,DXGI_FORMAT_R8G8B8A8_UNORM,p.output.GetAddressOf())) ||
            FAILED(hr=dev->CreateUnorderedAccessView(p.color.Get(),nullptr,p.color_uav.GetAddressOf())) ||
            FAILED(hr=dev->CreateUnorderedAccessView(p.depth.Get(),nullptr,p.depth_uav.GetAddressOf())) ||
            FAILED(hr=dev->CreateUnorderedAccessView(p.motion.Get(),nullptr,p.motion_uav.GetAddressOf())) ||
            FAILED(hr=dev->CreateShaderResourceView(p.output.Get(),nullptr,p.output_srv.GetAddressOf())))
            return fail("presentation texture allocation failed",(unsigned)hr);
        ComPtr<ID3DBlob> code, errors;
        hr=D3DCompile(shader,sizeof shader-1,nullptr,nullptr,nullptr,"main","cs_5_0",
                       D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),errors.GetAddressOf());
        if (FAILED(hr)) return fail("conversion compile failed",(unsigned)hr);
        hr=dev->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,p.cs.GetAddressOf());
        if (FAILED(hr)) return fail("conversion shader failed",(unsigned)hr);
        auto result=NVSDK_NGX_D3D11_Init_with_ProjectID(
            "d6eb52a4-76be-44d5-88a2-ccfd28416f28",NVSDK_NGX_ENGINE_TYPE_CUSTOM,
            "Gamebreaker-Remaster-0.1",data_path,dev);
        if (NVSDK_NGX_FAILED(result)) return fail("NGX init failed",(unsigned)result);
        result=NVSDK_NGX_D3D11_GetCapabilityParameters(&p.params);
        if (NVSDK_NGX_FAILED(result) || !p.params) return fail("capability query failed",(unsigned)result);
        NVSDK_NGX_DLSS_Create_Params create={};
        create.Feature.InWidth=w; create.Feature.InHeight=h;
        create.Feature.InTargetWidth=ow; create.Feature.InTargetHeight=oh;
        create.Feature.InPerfQualityValue=NVSDK_NGX_PerfQuality_Value_MaxQuality;
        create.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                    NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        result=NGX_D3D11_CREATE_DLSS_EXT(ctx,&p.handle,p.params,&create);
        if (NVSDK_NGX_FAILED(result) || !p.handle) return fail("feature creation failed",(unsigned)result);
        const float zero[4]={};
        ctx->ClearUnorderedAccessViewFloat(p.motion_uav.Get(),zero);
        p.initialized=true;
    }
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    ID3D11ShaderResourceView *inputs[]={color_source,depth_source}, *no_inputs[2]={};
    ID3D11UnorderedAccessView *outputs[]={p.color_uav.Get(),p.depth_uav.Get()}, *no_outputs[2]={};
    ctx->CSSetShader(p.cs.Get(),nullptr,0);
    ctx->CSSetShaderResources(0,2,inputs);
    ctx->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
    ctx->Dispatch((w+15)/16,(h+15)/16,1);
    ctx->CSSetShaderResources(0,2,no_inputs);
    ctx->CSSetUnorderedAccessViews(0,2,no_outputs,nullptr);
    ctx->CSSetShader(nullptr,nullptr,0);
    NVSDK_NGX_D3D11_DLSS_Eval_Params eval={};
    eval.Feature.pInColor=p.color.Get(); eval.Feature.pInOutput=p.output.Get();
    eval.pInDepth=p.depth.Get(); eval.pInMotionVectors=p.motion.Get();
    eval.InRenderSubrectDimensions.Width=w; eval.InRenderSubrectDimensions.Height=h;
    eval.InReset=1; eval.InMVScaleX=eval.InMVScaleY=1.0f;
    eval.InPreExposure=eval.InExposureScale=1.0f;
    eval.InFrameTimeDeltaInMsec=1000.0f/120.0f;
    auto result=NGX_D3D11_EVALUATE_DLSS_EXT(ctx,p.handle,p.params,&eval);
    if (NVSDK_NGX_FAILED(result)) return fail("frame evaluation failed",(unsigned)result);
    std::snprintf(message,capacity,"evaluation success 0x%08X",(unsigned)result);
    return p.output_srv.Get(); // borrowed; retained by persistent bridge
}
