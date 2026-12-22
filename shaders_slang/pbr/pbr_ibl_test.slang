#include "platform.slang"
import pbr_brdf;
import sky_ibl;
import surface_shadow;
import point_light;
import gtao_sampling;
import aerial_perspective;
import scene_frame;

A3_UBO(1) ConstantBuffer<SceneFrameUBO> g_frame;
A3_UBO(2) ConstantBuffer<MeshMaterialUBO> g_material;
A3_PUSH_CONSTANT ConstantBuffer<ObjectPushData> g_push;

A3_TEX(0)  SamplerCubeArray skyIrradianceArray;
A3_TEX(1)  SamplerCubeArray skyPrefilterArray;
A3_TEX(2)  Sampler2D brdfLUT;
A3_TEX(3)  Sampler2D materialAlbedo;
A3_TEX(4)  Sampler2D materialNormal;
A3_TEX(5)  Sampler2D materialARM;
A3_TEX(6)  Sampler2D materialEmissive;
A3_TEX(7)  Sampler2DArray spotShadowMap;
A3_TEX(8)  Sampler2D ltc1;
A3_TEX(9)  Sampler2D ltc2;
A3_TEX(10) Sampler2D materialOcclusion;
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
    [[vk::location(2)]] float2 aTexCoords;
    [[vk::location(3)]] float3 aTangent;
    [[vk::location(4)]] float  aTangentSign;
};

struct VSOutput {
    float4 svPosition : SV_Position;
    float3 FragPos    : TEXCOORD0;
    float3 Normal     : TEXCOORD1;
    float2 TexCoords  : TEXCOORD2;
    float3 tbnT       : TEXCOORD3;
    float3 tbnB       : TEXCOORD4;
    float3 tbnN       : TEXCOORD5;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input) {
    VSOutput o;

    float3 rawNormal = mul(g_push.normalMatrix, float4(input.aNormal, 0.0)).xyz;
    float3 N = normalize(rawNormal);
    float3 T = mul(g_push.model, float4(input.aTangent, 0.0)).xyz;
    T -= dot(T, N) * N;
    if (dot(T, T) < 1e-8) {
        float3 reference = abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        T = cross(reference, N);
    }
    T = normalize(T);

    // Column triple product equals determinant(mat3(model)), completely invariant to matrix layout
    float3 col0 = mul(g_push.model, float4(1.0, 0.0, 0.0, 0.0)).xyz;
    float3 col1 = mul(g_push.model, float4(0.0, 1.0, 0.0, 0.0)).xyz;
    float3 col2 = mul(g_push.model, float4(0.0, 0.0, 1.0, 0.0)).xyz;
    float detModel3 = dot(col0, cross(col1, col2));
    float handedness = input.aTangentSign * (detModel3 < 0.0 ? -1.0 : 1.0);

    o.tbnT = T;
    o.tbnB = cross(N, T) * handedness;
    o.tbnN = N;

    float4 worldPosition = mul(g_push.model, float4(input.aPos, 1.0));
    o.svPosition = mul(mul(g_frame.projection, g_frame.view), worldPosition);
    o.FragPos = worldPosition.xyz;
    o.Normal = rawNormal;
    o.TexCoords = input.aTexCoords;
    return o;
}

float calculateAttenuation(float dist) {
    return 1.0 / (dist * dist);
}

float FloodLampIntensity(float3 position) {
    // Column 0 of model matrix = X basis vector (in Slang model[0] is row 0, so multiply by (1,0,0,0)!)
    float radius = 0.5 * length(mul(g_push.model, float4(1.0, 0.0, 0.0, 0.0)).xyz);
    int count = min(g_frame.pointLights.pointLightCount, MAX_POINT_LIGHTS);
    for (int i = 0; i < MAX_POINT_LIGHTS; ++i) {
        if (i >= count) break;
        float3 delta = position - g_frame.pointLights.lights[i].positionAndRange.xyz;
        if (dot(delta, delta) < radius * radius) return g_frame.pointLights.lights[i].rightAndIntensity.w;
    }
    return 0.0;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input, bool isFrontFacing : SV_IsFrontFace) : SV_Target0 {
    float2 fragCoordXY = input.svPosition.xy;
    bool useCustom = (g_material.useCustomMaterial != 0);

    float3 albedo = useCustom
        ? g_material.baseColorFactor
        : srgbToLinear(materialAlbedo.Sample(input.TexCoords).rgb) * g_material.baseColorFactor;
    float3 arm = useCustom ? float3(1.0) : materialARM.Sample(input.TexCoords).rgb;
    float surfaceRoughness = clamp(useCustom ? g_material.roughnessFactor : arm.g * g_material.roughnessFactor, 0.04, 1.0);
    float surfaceMetallic  = clamp(useCustom ? g_material.metallicFactor  : arm.b * g_material.metallicFactor,  0.0,  1.0);

    float3 geomNormal = normalize(input.Normal);
    float3 normal = geomNormal;
    if (!useCustom && g_material.hasNormalMap != 0) {
        float3 tangentNormal = materialNormal.Sample(input.TexCoords).rgb * 2.0 - 1.0;
        tangentNormal.xy *= g_material.normalScale;
        normal = normalize(input.tbnT * tangentNormal.x + input.tbnB * tangentNormal.y + input.tbnN * tangentNormal.z);
    }
    if (!isFrontFacing) {
        geomNormal = -geomNormal;
        normal = -normal;
    }
    surfaceRoughness = FilterSpecularRoughness(normal, surfaceRoughness);

    bool useDirLight = (g_frame.useDirectionalLight != 0);
    float3 lightDir = useDirLight
        ? normalize(g_frame.sunDirection)
        : normalize(g_frame.lightPos - input.FragPos);
    float3 viewDir = normalize(g_frame.viewPos - input.FragPos);

    float3 radiance = g_frame.lightIntensity;
    if (!useDirLight) {
        float dist = length(g_frame.lightPos - input.FragPos);
        radiance *= calculateAttenuation(dist);
    }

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

    float3 directLight = EvaluateDirectPBR(normal, viewDir, lightDir, albedo, surfaceRoughness, surfaceMetallic, radiance) * sunVisibility;

    float3 pointLight = EvaluatePointLights(
        g_frame.pointLights,
        spotShadowMap,
        spotShadowCompare,
        ltc1,
        ltc2,
        fragCoordXY,
        normal,
        geomNormal,
        viewDir,
        input.FragPos,
        albedo,
        surfaceRoughness,
        surfaceMetallic
    );
    if (g_frame.pointLights.penumbraLayer >= 0) {
        return float4(pointLight, 1.0);
    }

    float screenAO = SampleScreenGTAO(g_frame.gtao, gtaoTexture, fragCoordXY);
    if (g_frame.gtao.debugView != 0) {
        return float4(float3(screenAO), 1.0);
    }

    float materialAO = useCustom
        ? 1.0
        : lerp(1.0, materialOcclusion.Sample(input.TexCoords).r, g_material.occlusionStrength);
    float combinedAO = min(materialAO, screenAO);
    float3 aoFactor = (g_frame.gtao.useGTAO != 0) ? MultiBounceGTAO(g_frame.gtao, combinedAO, albedo) : float3(materialAO);

    float3 ambientLight = EvaluateSkyIBL(
        g_frame.skyIBL,
        skyIrradianceArray,
        skyPrefilterArray,
        brdfLUT,
        normal,
        viewDir,
        albedo,
        surfaceRoughness,
        surfaceMetallic,
        g_frame.environmentRotation
    ) * aoFactor;

    float3 emission = float3(0.0);
    if (!useCustom) {
        float3 texel = srgbToLinear(materialEmissive.Sample(input.TexCoords).rgb);
        emission = texel * g_material.emissiveFactor * g_material.emissiveStrength;
        if (g_material.isFloodLight != 0 || g_material.isFloodGlass != 0) {
            float intensity = FloodLampIntensity(input.FragPos);
            if (g_material.isFloodGlass != 0 && intensity > 0.0) discard;
            if (g_material.isFloodLight != 0) {
                float mask = max(texel.r, max(texel.g, texel.b));
                emission = float3(mask * g_material.emissiveStrength * intensity);
            }
        }
    }

    float3 color = ApplyAerialPerspective(
        g_frame.aerial,
        aerialPerspectiveVolume,
        fragCoordXY,
        directLight + pointLight + ambientLight + emission,
        input.FragPos,
        g_frame.viewPos
    );
    if (g_frame.outputLinear == 0) {
        color = color / (color + float3(1.0));
        color = pow(max(color, float3(0.0)), float3(1.0 / 2.2));
    }
    return float4(color, 1.0);
}
