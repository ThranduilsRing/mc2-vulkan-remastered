// Shared fullscreen-triangle vertex shader (no vertex buffer): gl_VertexIndex 0..2 -> one oversized triangle,
// TexCoord = [0,1] screen UV. One module serves every fullscreen pass (composite, motion vectors, SMAA/AA, edge fog,
// OOB fog, valley fog, shadow resolve and debug overlay, cloud shadow, shoreline) instead of eight byte-identical copies.
#version 450

layout(location = 0) out vec2 TexCoord;

void main() {
    TexCoord = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(TexCoord * 2.0 - 1.0, 0.0, 1.0);
}
