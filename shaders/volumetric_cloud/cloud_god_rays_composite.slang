#include "platform.slang"
import fullscreen;

A3_TEX(0) Sampler2D godRayTexture;

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    return godRayTexture.Sample(input.screenUV);
}
