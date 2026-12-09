// Optional MSVC-built bridge for the Clang-built Gamebreaker renderer.
// One-shot live frame diagnostic only: no output is displayed, no temporal
// history is retained, and zero motion is used solely to test the API path.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <new>
#include "gb_ngx_motion.h"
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
    ComPtr<ID3D11Texture2D> low[2], tiles, bias;
    ComPtr<ID3D11UnorderedAccessView> low_uav[2], tiles_uav, bias_uav;
    ComPtr<ID3D11ShaderResourceView> low_srv[2], tiles_srv, color_srv;
    ComPtr<ID3D11ComputeShader> down, match, expand;
    unsigned last_frame=0, current=0;
    bool have_history=false;
};
static PresentState *presentation=nullptr;
extern "C" __declspec(dllexport) ID3D11ShaderResourceView *gb_ngx_present_v4(
    ID3D11Device *dev, ID3D11DeviceContext *ctx,
    ID3D11ShaderResourceView *color_source, ID3D11ShaderResourceView *depth_source,
    const wchar_t *data_path, unsigned frame, int temporal, int dlaa, char *message, unsigned capacity)
{
    constexpr UINT ow=3840,oh=2160;
    const UINT w=dlaa?ow:2560,h=dlaa?oh:1440;
    const UINT lw=w/4,lh=h/4,tw=(w+15)/16,th=(h+15)/16;
    const bool warmup=!color_source && !depth_source;
    const auto fail = [&](const char *stage, unsigned code) -> ID3D11ShaderResourceView * {
        std::snprintf(message,capacity,"%s: 0x%08X",stage,code);
        return nullptr;
    };
    if (!warmup && (!color_source || !depth_source)) return fail("missing frame input",0);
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
        if (temporal) {
            auto tex = [&](UINT tw,UINT th,DXGI_FORMAT fmt,ComPtr<ID3D11Texture2D>& t,
                           ComPtr<ID3D11UnorderedAccessView>& u,ComPtr<ID3D11ShaderResourceView>* v) -> HRESULT {
                HRESULT r=make(tw,th,fmt,t.GetAddressOf());
                if (SUCCEEDED(r)) r=dev->CreateUnorderedAccessView(t.Get(),nullptr,u.GetAddressOf());
                if (SUCCEEDED(r) && v) r=dev->CreateShaderResourceView(t.Get(),nullptr,v->GetAddressOf());
                return r;
            };
            for (int i=0;i<2;i++)
                if (FAILED(hr=tex(lw,lh,DXGI_FORMAT_R32G32_FLOAT,p.low[i],p.low_uav[i],&p.low_srv[i])))
                    return fail("motion history allocation failed",(unsigned)hr);
            if (FAILED(hr=tex(tw,th,DXGI_FORMAT_R32G32B32A32_FLOAT,p.tiles,p.tiles_uav,&p.tiles_srv)) ||
                FAILED(hr=tex(w,h,DXGI_FORMAT_R8_UNORM,p.bias,p.bias_uav,nullptr)) ||
                FAILED(hr=dev->CreateShaderResourceView(p.color.Get(),nullptr,p.color_srv.GetAddressOf())))
                return fail("motion texture allocation failed",(unsigned)hr);
            auto compile = [&](const char *source,size_t size,ComPtr<ID3D11ComputeShader>& cs) -> HRESULT {
                ComPtr<ID3DBlob> blob,diagnostics;
                HRESULT r=D3DCompile(source,size,nullptr,nullptr,nullptr,"main","cs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3,0,blob.GetAddressOf(),diagnostics.GetAddressOf());
                if (FAILED(r)) {
                    if (diagnostics) std::snprintf(message,capacity,"motion shader: %.200s",
                        static_cast<const char *>(diagnostics->GetBufferPointer()));
                    return r;
                }
                return dev->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,cs.GetAddressOf());
            };
            if (FAILED(hr=compile(motion_downsample,sizeof motion_downsample-1,p.down)) ||
                FAILED(hr=compile(motion_match,sizeof motion_match-1,p.match)) ||
                FAILED(hr=compile(motion_expand,sizeof motion_expand-1,p.expand))) {
                if (!message[0]) return fail("motion shader failed",(unsigned)hr);
                return nullptr;
            }
        }
        auto result=NVSDK_NGX_D3D11_Init_with_ProjectID(
            "d6eb52a4-76be-44d5-88a2-ccfd28416f28",NVSDK_NGX_ENGINE_TYPE_CUSTOM,
            "Gamebreaker-Remaster-0.1",data_path,dev);
        if (NVSDK_NGX_FAILED(result)) return fail("NGX init failed",(unsigned)result);
        result=NVSDK_NGX_D3D11_GetCapabilityParameters(&p.params);
        if (NVSDK_NGX_FAILED(result) || !p.params) return fail("capability query failed",(unsigned)result);
        NVSDK_NGX_DLSS_Create_Params create={};
        create.Feature.InWidth=w; create.Feature.InHeight=h;
        create.Feature.InTargetWidth=ow; create.Feature.InTargetHeight=oh;
        create.Feature.InPerfQualityValue=dlaa?NVSDK_NGX_PerfQuality_Value_DLAA:NVSDK_NGX_PerfQuality_Value_MaxQuality;
        create.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                    NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        result=NGX_D3D11_CREATE_DLSS_EXT(ctx,&p.handle,p.params,&create);
        if (NVSDK_NGX_FAILED(result) || !p.handle) return fail("feature creation failed",(unsigned)result);
        const float zero[4]={};
        ctx->ClearUnorderedAccessViewFloat(p.motion_uav.Get(),zero);
        p.initialized=true;
    }
    if (warmup) {
        // Prime inference with valid synthetic resources before gameplay.
        // Never retain synthetic history or present the synthetic image.
        const float gray[4]={0.25f,0.25f,0.25f,1.0f}, z[4]={0.5f,0,0,0}, zero[4]={};
        ctx->ClearUnorderedAccessViewFloat(p.color_uav.Get(),gray);
        ctx->ClearUnorderedAccessViewFloat(p.depth_uav.Get(),z);
        ctx->ClearUnorderedAccessViewFloat(p.motion_uav.Get(),zero);
        if (temporal) {
            const float one[4]={1,1,1,1};
            ctx->ClearUnorderedAccessViewFloat(p.bias_uav.Get(),one);
        }
    } else {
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
    }
    bool reset=warmup || !temporal || !p.have_history || frame!=p.last_frame+1u;
    if (temporal && !warmup) {
        auto dispatch = [&](ID3D11ComputeShader *cs,UINT ns,ID3D11ShaderResourceView **srvs,
                            UINT nu,ID3D11UnorderedAccessView **uavs,UINT gx,UINT gy) {
            ID3D11ShaderResourceView *empty_s[3]={};
            ID3D11UnorderedAccessView *empty_u[2]={};
            ctx->CSSetShader(cs,nullptr,0);
            ctx->CSSetShaderResources(0,ns,srvs);
            ctx->CSSetUnorderedAccessViews(0,nu,uavs,nullptr);
            ctx->Dispatch(gx,gy,1);
            ctx->CSSetShaderResources(0,ns,empty_s);
            ctx->CSSetUnorderedAccessViews(0,nu,empty_u,nullptr);
            ctx->CSSetShader(nullptr,nullptr,0);
        };
        ID3D11ShaderResourceView *down_inputs[]={color_source,depth_source};
        ID3D11UnorderedAccessView *down_outputs[]={p.low_uav[p.current].Get()};
        dispatch(p.down.Get(),2,down_inputs,1,down_outputs,(lw+7)/8,(lh+7)/8);
        if (!reset) {
            ID3D11ShaderResourceView *match_inputs[]={p.low_srv[p.current].Get(),p.low_srv[1-p.current].Get()};
            ID3D11UnorderedAccessView *match_outputs[]={p.tiles_uav.Get()};
            dispatch(p.match.Get(),2,match_inputs,1,match_outputs,(tw+7)/8,(th+7)/8);
            ID3D11ShaderResourceView *expand_inputs[]={p.tiles_srv.Get(),p.color_srv.Get(),p.low_srv[1-p.current].Get()};
            ID3D11UnorderedAccessView *expand_outputs[]={p.motion_uav.Get(),p.bias_uav.Get()};
            dispatch(p.expand.Get(),3,expand_inputs,2,expand_outputs,tw,th);
        } else {
            const float zero[4]={}, one[4]={1,1,1,1};
            ctx->ClearUnorderedAccessViewFloat(p.motion_uav.Get(),zero);
            ctx->ClearUnorderedAccessViewFloat(p.bias_uav.Get(),one);
        }
    }
    NVSDK_NGX_D3D11_DLSS_Eval_Params eval={};
    eval.Feature.pInColor=p.color.Get(); eval.Feature.pInOutput=p.output.Get();
    eval.pInDepth=p.depth.Get(); eval.pInMotionVectors=p.motion.Get();
    eval.InRenderSubrectDimensions.Width=w; eval.InRenderSubrectDimensions.Height=h;
    eval.InReset=reset ? 1 : 0;
    if (temporal) eval.pInBiasCurrentColorMask=p.bias.Get();
    eval.InMVScaleX=eval.InMVScaleY=1.0f;
    eval.InPreExposure=eval.InExposureScale=1.0f;
    eval.InFrameTimeDeltaInMsec=1000.0f/120.0f;
    auto result=NGX_D3D11_EVALUATE_DLSS_EXT(ctx,p.handle,p.params,&eval);
    if (NVSDK_NGX_FAILED(result)) return fail("frame evaluation failed",(unsigned)result);
    if (temporal && !warmup) { p.have_history=true; p.last_frame=frame; p.current=1-p.current; }
    if (warmup) p.have_history=false;
    std::snprintf(message,capacity,"evaluation success 0x%08X; history=%s",(unsigned)result,reset?"reset":"retained");
    return p.output_srv.Get(); // borrowed; retained by persistent bridge
}
