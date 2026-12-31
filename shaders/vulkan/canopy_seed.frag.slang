// The scene depth into every sample of the leaf pass's own depth.
[[vk::binding(7,3)]] Texture2D<float> sceneDepth;
[shader("fragment")]
float main(float4 pixel:SV_Position):SV_Depth {
    return sceneDepth.Load(int3(int2(pixel.xy),0));
}
