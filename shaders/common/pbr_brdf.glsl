#ifndef PI
#define PI 3.14159265358979323846
#endif

vec3 srgbToLinear(vec3 value) {
    return mix(pow((value + 0.055) / 1.055, vec3(2.4)), value / 12.92, lessThanEqual(value, vec3(0.04045)));
}

float FilterSpecularRoughness(vec3 normal, float roughness) {
    const float pixelVariance = 1.0 / 12.0;
    const float maxKernelWidth = 0.2;
    vec3 dx = dFdx(normal);
    vec3 dy = dFdy(normal);
    float variance = pixelVariance * (dot(dx, dx) + dot(dy, dy));
    // Add the pixel footprint in GGX alpha squared, then return perceptual roughness.
    float alpha = roughness * roughness;
    float kernel2 = min(2.0 * variance, maxKernelWidth * maxKernelWidth);
    return sqrt(sqrt(min(alpha * alpha + kernel2, 1.0)));
}

float NDF_GGX(float roughness, vec3 normal, vec3 halfDir) {
    float roughness2 = roughness * roughness;
    float cosTheta = max(0.0, dot(normal, halfDir));
    float cosTheta2 = cosTheta * cosTheta;
    float denom = (cosTheta2 * (roughness2 - 1.0) + 1.0);
    return roughness2 / (PI * denom * denom);
}

float GEO_GGX_sub(vec3 normal, vec3 rayDir, float k) {
    float NdotV = max(dot(normal, rayDir), 0.0);
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GEO_GGX(vec3 normal, vec3 viewDir, vec3 lightDir, float k) {
    return GEO_GGX_sub(normal, viewDir, k) * GEO_GGX_sub(normal, lightDir, k);
}

vec3 BRDF_CookTorrance(float ndf, vec3 fresnel, float geo, vec3 viewDir, vec3 lightDir, vec3 normal) {
    float NdotV = max(dot(normal, viewDir), 0.001);
    float NdotL = max(dot(normal, lightDir), 0.001);
    return ndf * fresnel * geo / (4.0 * NdotV * NdotL);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness) {
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 EvaluateDirectPBR(
    vec3 normal,
    vec3 viewDir,
    vec3 lightDir,
    vec3 albedo,
    float roughness,
    float metallic,
    vec3 radiance
) {
    vec3 halfDir = normalize(lightDir + viewDir);
    float kDirect = (roughness + 1.0) * (roughness + 1.0) / 8.0;

    float NdotL = max(dot(normal, lightDir), 0.0);
    float HdotV = max(dot(halfDir, viewDir), 0.0);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 fresnel = F0 + (1.0 - F0) * pow(1.0 - HdotV, 5.0);

    float ndf = NDF_GGX(roughness, normal, halfDir);
    float geo = GEO_GGX(normal, viewDir, lightDir, kDirect);

    vec3 specular = BRDF_CookTorrance(ndf, fresnel, geo, viewDir, lightDir, normal);
    vec3 diffuse = albedo / PI * (1.0 - fresnel);

    return (specular + diffuse) * radiance * NdotL;
}
