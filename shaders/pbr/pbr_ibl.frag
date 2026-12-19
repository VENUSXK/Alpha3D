#version 330 core
#define PI 3.14159265358979323846
// material

struct Material {
    sampler2D albedo_1;
    sampler2D normal_1;
    sampler2D arm_1;
    sampler2D emissive_1;
    sampler2D occlusion_1;
    vec3 baseColorFactor;
    vec3 emissiveFactor;
    float emissiveStrength;
    float normalScale;
    float occlusionStrength;
    float roughnessFactor;
    float metallicFactor;
    bool hasNormalMap;
}; 

uniform Material material;

// light
struct Light {
    vec3 position;
    vec3 intensity;
};

uniform samplerCube irradianceMap;
uniform samplerCube prefilterMap;
uniform sampler2D   brdfLUT;  

uniform Light light;

out vec4 FragColor;

in vec3 Normal;
in vec3 FragPos;
in vec2 TexCoords;

in mat3 TBN;

uniform vec3 lightPos;
uniform vec3 viewPos;

uniform bool isLight = false;
uniform bool lightOn = false;
uniform vec3 emissiveIntensity = vec3(0.0f, 0.0f, 0.0f);

float calculateAttenuation(float distance){
    return 1.0 / (distance * distance);
}

float NDF_GGX(float roughness, vec3 normal, vec3 half_dir){
    float roughness2 = roughness * roughness;
    
    float cosTheta = max(0, dot(normal, half_dir));
    float cosTheta2 = cosTheta * cosTheta;

    float denom = (cosTheta2 * (roughness2 - 1) + 1);
    return roughness2 / (PI * denom * denom);
}

float GEO_GGX_sub(vec3 normal, vec3 ray_dir, float k){
    float NdotV = max(dot(normal, ray_dir), 0.0);
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GEO_GGX(vec3 normal, vec3 view_dir, vec3 light_dir, float k){
    return GEO_GGX_sub(normal, view_dir, k) * GEO_GGX_sub(normal, light_dir, k);
}

vec3 BRDF_CookTorrance(float ndf, vec3 fresnel, float geo, vec3 view_dir, vec3 light_dir, vec3 normal){
    float NdotV = max(dot(normal, view_dir), 0.001);
    float NdotL = max(dot(normal, light_dir), 0.001);
    return ndf * fresnel * geo / (4.0 * NdotV * NdotL);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
    return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}  



vec3 srgbToLinear(vec3 value) {
    return mix(pow((value + 0.055) / 1.055, vec3(2.4)), value / 12.92, lessThanEqual(value, vec3(0.04045)));
}

void main()
{
    vec3 albedo = srgbToLinear(texture(material.albedo_1, TexCoords).rgb) * material.baseColorFactor;

    vec3 normal = normalize(Normal);
    if (material.hasNormalMap) {
        vec3 tangentNormal = texture(material.normal_1, TexCoords).rgb * 2.0 - 1.0;
        tangentNormal.xy *= material.normalScale;
        normal = normalize(TBN * tangentNormal);
    }

    vec3 arm    = texture(material.arm_1, TexCoords).rgb;
    float ao = mix(1.0, texture(material.occlusion_1, TexCoords).r, material.occlusionStrength);
    float roughness = clamp(arm.g * material.roughnessFactor, 0.04, 1.0);
    float metallic = clamp(arm.b * material.metallicFactor, 0.0, 1.0);

    vec3 light_dir = normalize(lightPos - FragPos);
    vec3 view_dir = normalize(viewPos - FragPos);
    vec3 half_dir = normalize(light_dir + view_dir);

    // pbr specular
    float k_direct = (roughness + 1) * (roughness + 1) / 8;

    float NdotV = max(dot(normal, view_dir), 0.0);
    float NdotL = max(dot(normal, light_dir), 0.0);
    float HdotV = max(dot(half_dir, view_dir), 0.0);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 fresnel = F0 + (1.0 - F0) * pow(1.0 - HdotV, 5.0);

    float ndf_ggx = NDF_GGX(roughness, normal, half_dir);
    float geo_ggx = GEO_GGX(normal, view_dir, light_dir, k_direct);

    vec3 BRDF_specular = BRDF_CookTorrance(ndf_ggx, fresnel, geo_ggx, view_dir, light_dir, normal);

    // pbr diffuse
    vec3 BRDF_diffuse = albedo / PI * (1 - fresnel);

    float distance = length(lightPos - FragPos);
    float attenuation = calculateAttenuation(distance);

    vec3 radiance = light.intensity * attenuation;

    vec3 L0 = (BRDF_specular + BRDF_diffuse) * radiance * NdotL;


    // ibl diffuse
    vec3 kS_ibl = fresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD = 1.0 - kS_ibl;
    kD *= 1.0 - metallic;
    vec3 irradiance = texture(irradianceMap, normal).rgb;
    vec3 diffuse    = irradiance * albedo;

    vec3 reflect_dir = reflect(-view_dir, normal);   

    // ibl specular

    const float MAX_REFLECTION_LOD = 4.0;
    vec3 prefilteredColor = textureLod(prefilterMap, reflect_dir, roughness * MAX_REFLECTION_LOD).rgb;  

    vec2 envBRDF = textureLod(brdfLUT, vec2(NdotV, roughness), 0.0).rg;
    vec3 specular = prefilteredColor * (kS_ibl * envBRDF.x + envBRDF.y);

    vec3 ambient = (kD * diffuse + specular) * ao;


    // emissive

    vec3 emission = srgbToLinear(texture(material.emissive_1, TexCoords).rgb) * material.emissiveFactor * material.emissiveStrength;
    vec3 color = L0 + ambient + emission;

    if(isLight){
        float emissive = texture(material.emissive_1, TexCoords).r;
        emissive = pow(emissive, 2.2); // sRGB 转线性
        vec3 emissiveColor = emissive * emissiveIntensity;
        color += emissiveColor; // 先加 emissive
    }

    // result
    
    FragColor = vec4(color, 1.0);

}
