// Shared current-frame displacement, bilinear periodic sampling of both cascades.
[[vk::binding(19, 0)]] StructuredBuffer<float4> shoreFFT;
float3 fftCascade(float2 p, uint cascade) {
    float2 q=frac(p/(cascade==0u?256.0:64.0))*64.0;
    int2 a=int2(floor(q)); float2 f=frac(q);
    uint base=cascade*4096u;
    return lerp(lerp(shoreFFT[base+uint(a.y&63)*64u+uint(a.x&63)].xyz,
                   shoreFFT[base+uint(a.y&63)*64u+uint((a.x+1)&63)].xyz,f.x),
               lerp(shoreFFT[base+uint((a.y+1)&63)*64u+uint(a.x&63)].xyz,
                   shoreFFT[base+uint((a.y+1)&63)*64u+uint((a.x+1)&63)].xyz,f.x),f.y);
}
float3 fftShore(float2 p,float depth) {
    float shortening=lerp(1.8,1.0,smoothstep(0.0,18.0,depth));
    return (fftCascade(p*shortening,0u)+fftCascade(p*shortening,1u))
          *smoothstep(0.0,6.0,depth);
}
