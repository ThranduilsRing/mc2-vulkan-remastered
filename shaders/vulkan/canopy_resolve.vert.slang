[shader("vertex")]
float4 main(uint i:SV_VertexID):SV_Position {
    return float4(float2((i<<1)&2,i&2)*2.-1.,0.,1.);
}
