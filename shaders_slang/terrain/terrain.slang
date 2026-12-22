#include "platform.slang"
import pbr_brdf;
import sky_ibl;
import surface_shadow;
import point_light;
import gtao_sampling;
import aerial_perspective;
import scene_frame;

A3_UBO(1) ConstantBuffer<SceneFrameUBO> g_frame;
A3_PUSH_CONSTANT ConstantBuffer<ObjectPushData> g_push;

A3_TEX(0)  SamplerCubeArray skyIrradianceArray;
A3_TEX(1)  SamplerCubeArray skyPrefilterArray;
A3_TEX(2)  Sampler2D brdfLUT;
A3_TEX(7)  Sampler2DArray spotShadowMap;
A3_TEX(8)  Sampler2D ltc1;
A3_TEX(9)  Sampler2D ltc2;
A3_TEX(11) Sampler3D cloudLowFreqNoiseTex;
A3_TEX(12) Sampler3D aerialPerspectiveVolume;
A3_TEX(13) Sampler2DArray surfaceShadowMap;
A3_TEX(14) Sampler2D cloudMapTex;
A3_TEX(15) Sampler2D cloudHeightTex;
A3_TEX(16) Sampler2DArrayShadow spotShadowCompare;
A3_TEX(17) Sampler2D gtaoTexture;

struct VSInput {
    [[vk::location(0)]] float3 aPos;
    [[vk::location(1)]] float3 aNormal;
};

struct VSOutput {
    float4 svPosition : SV_Position;
    float3 FragPos    : TEXCOORD0;
    float3 Normal     : TEXCOORD1;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input) {
    VSOutput o;
    float4 worldPosition = mul(g_push.model, float4(input.aPos, 1.0));
    o.FragPos = worldPosition.xyz;
    o.Normal = mul(g_push.normalMatrix, float4(input.aNormal, 0.0)).xyz;
    o.svPosition = mul(mul(g_frame.projection, g_frame.view), worldPosition);
    return o;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target0 {
    float2 fragCoordXY = input.svPosition.xy;
    float3 normal = normalize(input.Normal);
    float roughness = FilterSpecularRoughness(normal, 0.9);
    float metallic = 0.0;

    // Procedural dark gray grid across the terrain
    float2 gridUV = input.FragPos.xz / 10.0;
    float2 gridFootprint = max(fwidth(gridUV), float2(1e-6));
    float2 lineDistance = abs(frac(gridUV - 0.5) - 0.5) / gridFootprint;
    float gridLine = 1.0 - smoothstep(0.0, 0.8, min(lineDistance.x, lineDistance.y));
    gridLine *= 1.0 - smoothstep(0.1, 0.5, max(gridFootprint.x, gridFootprint.y));
    float3 albedo = lerp(float3(0.035), float3(0.065), gridLine);

    float3 lightDir = normalize(g_frame.sunDirection);
    float3 viewDir = normalize(g_frame.viewPos - input.FragPos);

    float sunVisibility = EvaluateSurfaceShadow(
        g_frame.surfaceShadow,
        g_frame.analyticCloud,
        surfaceShadowMap,
        cloudLowFreqNoiseTex,
        cloudMapTex,
        cloudHeightTex,
        fragCoordXY,
        input.FragPos,
        normal,
        lightDir,
        g_frame.viewPos
    ) * SampleContactShadow(g_frame.gtao, gtaoTexture, fragCoordXY);

    float3 directLight = EvaluateDirectPBR(normal, viewDir, lightDir, albedo, roughness, metallic, g_frame.lightIntensity) * sunVisibility;

    float3 pointLight = EvaluatePointLights(
        g_frame.pointLights,
        spotShadowMap,
        spotShadowCompare,
        ltc1,
        ltc2,
        fragCoordXY,
        normal,
        normal,
        viewDir,
        input.FragPos,
        albedo,
        roughness,
        metallic
    );
    if (g_frame.pointLights.penumbraLayer >= 0) {
        return float4(pointLight, 1.0);
    }

    float screenAO = SampleScreenGTAO(g_frame.gtao, gtaoTexture, fragCoordXY);
    if (g_frame.gtao.debugView != 0) {
        return float4(float3(screenAO), 1.0);
    }

    float3 aoFactor = (g_frame.gtao.useGTAO != 0) ? MultiBounceGTAO(g_frame.gtao, screenAO, albedo) : float3(1.0);
    float4x4 identity4 = float4x4(
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0
    );
    float3 ambientLight = EvaluateSkyIBL(
        g_frame.skyIBL,
        skyIrradianceArray,
        skyPrefilterArray,
        brdfLUT,
        normal,
        viewDir,
        albedo,
        roughness,
        metallic,
        identity4
    ) * aoFactor;

    float3 color = ApplyAerialPerspective(
        g_frame.aerial,
        aerialPerspectiveVolume,
        fragCoordXY,
        directLight + pointLight + ambientLight,
        input.FragPos,
        g_frame.viewPos
    );
    return float4(color, 1.0);
}
