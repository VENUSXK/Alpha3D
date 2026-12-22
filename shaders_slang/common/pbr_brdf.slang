module pbr_brdf;

public static const float PI = 3.14159265358979323846;

float srgbChannelToLinear(float c) {
    return (c <= 0.04045) ? (c / 12.92) : pow(max((c + 0.055) / 1.055, 0.0), 2.4);
}

public float3 srgbToLinear(float3 value) {
    return float3(
        srgbChannelToLinear(value.x),
        srgbChannelToLinear(value.y),
        srgbChannelToLinear(value.z)
    );
}

public float FilterSpecularRoughness(float3 normal, float roughness) {
    const float pixelVariance = 1.0 / 12.0;
    const float maxKernelWidth = 0.2;
    float3 dx = ddx(normal);
    float3 dy = ddy(normal);
    float variance = pixelVariance * (dot(dx, dx) + dot(dy, dy));
    float alpha = roughness * roughness;
    float kernel2 = min(2.0 * variance, maxKernelWidth * maxKernelWidth);
    return sqrt(sqrt(min(alpha * alpha + kernel2, 1.0)));
}

public float NDF_GGX(float roughness, float3 normal, float3 halfDir) {
    float roughness2 = roughness * roughness;
    float cosTheta = max(0.0, dot(normal, halfDir));
    float cosTheta2 = cosTheta * cosTheta;
    float denom = (cosTheta2 * (roughness2 - 1.0) + 1.0);
    return roughness2 / (PI * denom * denom);
}

public float GEO_GGX_sub(float3 normal, float3 rayDir, float k) {
    float NdotV = max(dot(normal, rayDir), 0.0);
    return NdotV / (NdotV * (1.0 - k) + k);
}

public float GEO_GGX(float3 normal, float3 viewDir, float3 lightDir, float k) {
    return GEO_GGX_sub(normal, viewDir, k) * GEO_GGX_sub(normal, lightDir, k);
}

public float3 BRDF_CookTorrance(float ndf, float3 fresnel, float geo, float3 viewDir, float3 lightDir, float3 normal) {
    float NdotV = max(dot(normal, viewDir), 0.001);
    float NdotL = max(dot(normal, lightDir), 0.001);
    return ndf * fresnel * geo / (4.0 * NdotV * NdotL);
}

public float3 fresnelSchlickRoughness(float cosTheta, float3 F0, float roughness) {
    return F0 + (max(float3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

public float3 EvaluateDirectPBR(
    float3 normal,
    float3 viewDir,
    float3 lightDir,
    float3 albedo,
    float roughness,
    float metallic,
    float3 radiance
) {
    float3 halfDir = normalize(lightDir + viewDir);
    float kDirect = (roughness + 1.0) * (roughness + 1.0) / 8.0;

    float NdotL = max(dot(normal, lightDir), 0.0);
    float HdotV = max(dot(halfDir, viewDir), 0.0);

    float3 F0 = lerp(float3(0.04), albedo, metallic);
    float3 fresnel = F0 + (1.0 - F0) * pow(1.0 - HdotV, 5.0);

    float ndf = NDF_GGX(roughness, normal, halfDir);
    float geo = GEO_GGX(normal, viewDir, lightDir, kDirect);

    float3 specular = BRDF_CookTorrance(ndf, fresnel, geo, viewDir, lightDir, normal);
    float3 diffuse = albedo / PI * (1.0 - fresnel);

    return (specular + diffuse) * radiance * NdotL;
}
