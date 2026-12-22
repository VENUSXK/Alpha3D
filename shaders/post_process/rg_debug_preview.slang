#include "platform.slang"
import fullscreen;

struct DebugPreviewPushData {
    int sourceType;     // 0=Tex2D, 1=Tex2DArray, 2=Tex3D, 3=TexCube, 4=TexCubeArray
    int layerOrSlice;   // layer index for 2DArray/CubeArray, slice index for 3D
    int depthOrLayers;  // total slices/layers
    int cubeFace;       // 0..5 (+X, -X, +Y, -Y, +Z, -Z)
    float mipLevel;
    int channelMode;    // 0=Auto, 1=R, 2=G, 3=B, 4=A
    int channelCount;   // 1, 2, 3, or 4
    int isDepth;
    int remapDepth;
    float depthPower;
    int tonemapHDR;
    float exposure;
    float2 viewportSize;
    int drawBorder;
    int _pad0;
};

A3_PUSH_CONSTANT ConstantBuffer<DebugPreviewPushData> g_push;
A3_TEX(0) Sampler2D        uTex2D;
A3_TEX(1) Sampler2DArray   uTex2DArray;
A3_TEX(2) Sampler3D        uTex3D;
A3_TEX(3) SamplerCube      uTexCube;
A3_TEX(4) SamplerCubeArray uTexCubeArray;

float3 CubeFaceDirection(int face, float2 uv) {
    float2 p = uv * 2.0 - 1.0;
    if (face == 0) return normalize(float3( 1.0, -p.y, -p.x));
    if (face == 1) return normalize(float3(-1.0, -p.y,  p.x));
    if (face == 2) return normalize(float3( p.x,  1.0,  p.y));
    if (face == 3) return normalize(float3( p.x, -1.0, -p.y));
    if (face == 4) return normalize(float3( p.x, -p.y,  1.0));
    return normalize(float3(-p.x, -p.y, -1.0));
}

[shader("vertex")]
FullscreenVSOutput vertexMain(uint vertexID : SV_VertexID) {
    return EvalFullscreenTriangle(vertexID);
}

[shader("fragment")]
float4 fragmentMain(FullscreenVSOutput input) : SV_Target0 {
    float2 screenUV = input.screenUV;
    if (g_push.drawBorder != 0 && g_push.viewportSize.x > 4.0 && g_push.viewportSize.y > 4.0) {
        float2 px = screenUV * g_push.viewportSize;
        if (px.x < 2.0 || px.y < 2.0 || px.x > g_push.viewportSize.x - 2.0 || px.y > g_push.viewportSize.y - 2.0) {
            return float4(0.95, 0.78, 0.25, 1.0);
        }
    }

    float4 s = float4(0.0, 0.0, 0.0, 1.0);
    if (g_push.sourceType == 0) {
        s = uTex2D.SampleLevel(screenUV, g_push.mipLevel);
    } else if (g_push.sourceType == 1) {
        s = uTex2DArray.SampleLevel(float3(screenUV, float(g_push.layerOrSlice)), g_push.mipLevel);
    } else if (g_push.sourceType == 2) {
        float w = (float(g_push.layerOrSlice) + 0.5) / max(float(g_push.depthOrLayers), 1.0);
        s = uTex3D.SampleLevel(float3(screenUV, clamp(w, 0.0, 1.0)), g_push.mipLevel);
    } else if (g_push.sourceType == 3) {
        float3 dir = CubeFaceDirection(g_push.cubeFace, screenUV);
        s = uTexCube.SampleLevel(dir, g_push.mipLevel);
    } else if (g_push.sourceType == 4) {
        float3 dir = CubeFaceDirection(g_push.cubeFace, screenUV);
        s = uTexCubeArray.SampleLevel(float4(dir, float(g_push.layerOrSlice)), g_push.mipLevel);
    }

    float3 color = s.rgb;
    if (g_push.isDepth != 0) {
        float d = clamp(s.r, 0.0, 1.0);
        if (g_push.remapDepth != 0) {
            d = 1.0 - pow(clamp(1.0 - d, 0.0, 1.0), max(g_push.depthPower, 1.0));
        }
        color = float3(d);
    } else if (g_push.channelMode == 1) {
        color = float3(s.r);
    } else if (g_push.channelMode == 2) {
        color = float3(s.g);
    } else if (g_push.channelMode == 3) {
        color = float3(s.b);
    } else if (g_push.channelMode == 4) {
        color = float3(s.a);
    } else {
        if (g_push.channelCount == 1) {
            color = float3(s.r);
        } else if (g_push.channelCount == 2) {
            color = float3(s.r, s.g, 0.0);
        }
    }

    if (g_push.isDepth == 0) {
        color *= exp2(g_push.exposure);
        if (g_push.tonemapHDR != 0) {
            color = color / (float3(1.0) + max(color, float3(0.0)));
            color = pow(max(color, float3(0.0)), float3(1.0 / 2.2));
        }
    }

    return float4(clamp(color, 0.0, 1.0), 1.0);
}
