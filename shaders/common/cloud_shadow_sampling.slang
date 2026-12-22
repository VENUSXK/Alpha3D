module cloud_shadow_sampling;

public struct CloudShadowCSMParams {
    public float4x4 viewProjections[2];
    public float depthRange;
    public float strength;
    public int enabled;
    public int _pad;
};

float SampleCloudShadowLayer(
    CloudShadowCSMParams params,
    Sampler2DArray cloudShadowMap,
    int layer,
    float3 worldPosition,
    out float2 uv
) {
    float4 shadowPos = mul(params.viewProjections[layer], float4(worldPosition, 1.0));
    float3 shadowNdc = shadowPos.xyz / shadowPos.w;
    float3 shadowCoords = float3(shadowNdc.xy * 0.5 + 0.5, shadowNdc.z);
    uv = shadowCoords.xy;
    if (any(shadowCoords.xy < float2(0.0)) || any(shadowCoords.xy > float2(1.0))) return 1.0;
    if (shadowCoords.z <= 0.0) return 1.0;

    float3 beerData = cloudShadowMap.Sample(float3(shadowCoords.xy, float(layer))).rgb;
    float frontDepth = beerData.r;
    float meanExtinction = beerData.g;
    float maxOpticalDepth = beerData.b;

    float depthIntoCloud = max(shadowCoords.z - frontDepth, 0.0) * params.depthRange;
    float opticalDepth = min(depthIntoCloud * meanExtinction, maxOpticalDepth);
    return exp(-opticalDepth);
}

public float SampleCloudShadow(
    CloudShadowCSMParams params,
    Sampler2DArray cloudShadowMap,
    float3 worldPosition
) {
    if (params.enabled == 0 || params.strength <= 0.0) return 1.0;

    float2 uv0;
    float2 uv1;
    float shadow0 = SampleCloudShadowLayer(params, cloudShadowMap, 0, worldPosition, uv0);
    float shadow1 = SampleCloudShadowLayer(params, cloudShadowMap, 1, worldPosition, uv1);

    float2 edge0 = min(uv0, 1.0 - uv0);
    float weight0 = smoothstep(0.0, 0.15, min(edge0.x, edge0.y));

    float2 edge1 = min(uv1, 1.0 - uv1);
    float weight1 = smoothstep(0.0, 0.08, min(edge1.x, edge1.y));

    float farShadow = lerp(1.0, shadow1, weight1);
    float transmittance = lerp(farShadow, shadow0, weight0);
    return lerp(1.0, transmittance, params.strength);
}
