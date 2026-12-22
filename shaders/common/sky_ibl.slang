module sky_ibl;

import pbr_brdf;

public struct SkyIBLParams {
    public float4x4 skyRotation;
    public float4x4 moonRotation;
    public float3 skyScale;
    public float skySlice0;
    public float skySlice1;
    public float skyBlend;
    public float moonSlice0;
    public float moonSlice1;
    public float3 moonScale;
    public float moonBlend;
};

public float3 EvaluateSkyIBL(
    SkyIBLParams params,
    SamplerCubeArray skyIrradianceArray,
    SamplerCubeArray skyPrefilterArray,
    Sampler2D brdfLUT,
    float3 normal,
    float3 viewDir,
    float3 albedo,
    float roughness,
    float metallic,
    float4x4 envRotation
) {
    float NdotV = max(dot(normal, viewDir), 0.0);
    float3 F0 = lerp(float3(0.04), albedo, metallic);

    float3 kS = fresnelSchlickRoughness(NdotV, F0, roughness);
    float3 kD = (1.0 - kS) * (1.0 - metallic);

    float3 reflectDir = reflect(-viewDir, normal);
    const float MAX_REFLECTION_LOD = 4.0;
    float reflectionLod = roughness * MAX_REFLECTION_LOD;

    float3 rotatedNormal = mul(envRotation, float4(normal, 0.0)).xyz;
    float3 rotatedReflect = mul(envRotation, float4(reflectDir, 0.0)).xyz;

    float3 irradiance = float3(0.0);
    float3 prefilteredColor = float3(0.0);

    if (dot(params.skyScale, float3(1.0)) > 1e-5) {
        float3 envNormal = normalize(mul(params.skyRotation, float4(rotatedNormal, 0.0)).xyz);
        float3 envReflect = normalize(mul(params.skyRotation, float4(rotatedReflect, 0.0)).xyz);
        float3 irr0 = skyIrradianceArray.Sample(float4(envNormal, params.skySlice0)).rgb;
        float3 irr1 = skyIrradianceArray.Sample(float4(envNormal, params.skySlice1)).rgb;
        irradiance += lerp(irr0, irr1, params.skyBlend) * params.skyScale;

        float3 pre0 = skyPrefilterArray.SampleLevel(float4(envReflect, params.skySlice0), reflectionLod).rgb;
        float3 pre1 = skyPrefilterArray.SampleLevel(float4(envReflect, params.skySlice1), reflectionLod).rgb;
        prefilteredColor += lerp(pre0, pre1, params.skyBlend) * params.skyScale;
    }

    if (dot(params.moonScale, float3(1.0)) > 1e-5) {
        float3 moonNormal = normalize(mul(params.moonRotation, float4(rotatedNormal, 0.0)).xyz);
        float3 moonReflect = normalize(mul(params.moonRotation, float4(rotatedReflect, 0.0)).xyz);
        float3 mIrr0 = skyIrradianceArray.Sample(float4(moonNormal, params.moonSlice0)).rgb;
        float3 mIrr1 = skyIrradianceArray.Sample(float4(moonNormal, params.moonSlice1)).rgb;
        irradiance += lerp(mIrr0, mIrr1, params.moonBlend) * params.moonScale;

        float3 mPre0 = skyPrefilterArray.SampleLevel(float4(moonReflect, params.moonSlice0), reflectionLod).rgb;
        float3 mPre1 = skyPrefilterArray.SampleLevel(float4(moonReflect, params.moonSlice1), reflectionLod).rgb;
        prefilteredColor += lerp(mPre0, mPre1, params.moonBlend) * params.moonScale;
    }

    float3 diffuse = irradiance * albedo;
    float2 envBRDF = brdfLUT.SampleLevel(float2(NdotV, roughness), 0.0).rg;
    float3 specular = prefilteredColor * (kS * envBRDF.x + envBRDF.y);

    return kD * diffuse + specular;
}
