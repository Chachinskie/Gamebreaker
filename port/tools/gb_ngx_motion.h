// Experimental screen-space motion estimation, in render pixels.
// Current-to-previous displacement, not engine-authored object motion.
// Match at quarter resolution, then expand to full DLSS input resolution.
static const char motion_downsample[] = R"hlsl(
Texture2D<float4> input_color : register(t0);
Texture2D<float> input_depth : register(t1);
RWTexture2D<float2> low : register(u0);
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint w,h; low.GetDimensions(w,h);
    if(id.x>=w || id.y>=h) return;
    int2 p=int2(id.xy)*4;
    float3 c=(input_color.Load(int3(p+int2(1,1),0)).rgb+
              input_color.Load(int3(p+int2(3,1),0)).rgb+
              input_color.Load(int3(p+int2(1,3),0)).rgb+
              input_color.Load(int3(p+int2(3,3),0)).rgb)*0.25;
    low[id.xy]=float2(dot(c,float3(0.299,0.587,0.114)),
                       input_depth.Load(int3(p+int2(2,2),0)));
}
)hlsl";
static const char motion_match[] = R"hlsl(
Texture2D<float2> current : register(t0);
Texture2D<float2> previous : register(t1);
RWTexture2D<float4> tiles : register(u0);
float2 get_sample(Texture2D<float2> t,int2 p) {
    uint w,h; t.GetDimensions(w,h);
    return t.Load(int3(clamp(p,int2(0,0),int2(w,h)-1),0));
}
float cost(int2 p,int2 v,float2 a,float2 b,float2 c,float2 d,float2 e) {
    float2 x=get_sample(previous,p+v)-a;
    float2 y=get_sample(previous,p+v+int2(-1,-1))-b;
    float2 z=get_sample(previous,p+v+int2(1,-1))-c;
    float2 q=get_sample(previous,p+v+int2(-1,1))-d;
    float2 r=get_sample(previous,p+v+int2(1,1))-e;
    float2 err=(abs(x)+abs(y)+abs(z)+abs(q)+abs(r))*0.2;
    return err.x+min(err.y*4.0,0.2)+0.0004*float(abs(v.x)+abs(v.y));
}
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint w,h; tiles.GetDimensions(w,h);
    if(id.x>=w || id.y>=h) return;
    int2 p=int2(id.xy)*4+2;
    float2 a=get_sample(current,p);
    float2 b=get_sample(current,p+int2(-1,-1));
    float2 c=get_sample(current,p+int2(1,-1));
    float2 d=get_sample(current,p+int2(-1,1));
    float2 e=get_sample(current,p+int2(1,1));
    int2 best=int2(0,0);
    float bestcost=cost(p,best,a,b,c,d,e);
    [unroll] for(int step=4;step>=1;step/=2) {
        int2 base=best;
        [unroll] for(int y=-1;y<=1;y++) {
            [unroll] for(int x=-1;x<=1;x++) {
                int2 v=base+int2(x,y)*step;
                float score=cost(p,v,a,b,c,d,e);
                if(score<bestcost) {bestcost=score;best=v;}
            }
        }
    }
    // Weak texture or poor matches should favor the current frame.
    float contrast=max(max(abs(a.x-b.x),abs(a.x-c.x)),
                       max(abs(a.x-d.x),abs(a.x-e.x)));
    float reject=max(saturate((bestcost-0.025)*12.0),1.0-saturate(contrast*20.0));
    tiles[id.xy]=float4(float2(best)*4.0,reject,0);
}
)hlsl";
static const char motion_expand[] = R"hlsl(
Texture2D<float4> tiles : register(t0);
Texture2D<float4> color : register(t1);
Texture2D<float2> previous : register(t2);
RWTexture2D<float2> vectors : register(u0);
RWTexture2D<float> bias : register(u1);
[numthreads(16,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint w,h; vectors.GetDimensions(w,h);
    if(id.x>=w || id.y>=h) return;
    float4 m=tiles.Load(int3(id.xy/16,0));
    int2 p=int2(id.xy)+int2(m.xy);
    bool outside=any(p<int2(0,0)) || any(p>=int2(w,h));
    float prev=previous.Load(int3(clamp(p/4,int2(0,0),int2(w/4,h/4)-1),0)).x;
    float luma=dot(color.Load(int3(id.xy,0)).rgb,float3(0.299,0.587,0.114));
    vectors[id.xy]=outside?float2(0,0):m.xy;
    bias[id.xy]=outside?1.0:max(m.z,saturate((abs(luma-prev)-0.05)*6.0));
}
)hlsl";
