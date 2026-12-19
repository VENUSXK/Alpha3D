#version 400 core

#include "common/pbr_brdf.glsl"
#include "common/sky_ibl.glsl"
#include "common/shadow.glsl"
#include "common/point_light.glsl"
#include "common/gtao.glsl"
#include "common/aerial_perspective.glsl"

uniform mat3 environmentRotation;
uniform mat4 model;

struct Material {
    sampler2D albedo_1;
    sampler2D normal_1;
    sampler2D arm_1;
    sampler2D emissive_1;
    sampler2D occlusion_1;
    vec3 baseColorFactor;
    vec3 emissiveFactor;
    float emissiveStrength;
    bool isFloodLight;
    bool isFloodGlass;
    float normalScale;
    float occlusionStrength;
    float roughnessFactor;
    float metallicFactor;
    bool hasNormalMap;
};
uniform Material material;
// Standalone material previews keep using their uniform values.
uniform bool useCustomMaterial = true;

struct Light {
    vec3 position;
    vec3 ambient;
    vec3 intensity;
};
uniform Light light;

uniform bool outputLinear;
uniform vec3 baseColor;
uniform float roughness;
uniform float metallic;
uniform vec3 lightPos;
uniform bool useDirectionalLight;
uniform vec3 sunDirection;
uniform vec3 viewPos;

in vec3 Normal;
in vec3 FragPos;
in vec2 TexCoords;
in mat3 TBN;

out vec4 FragColor;

float calculateAttenuation(float distance) {
    return 1.0 / (distance * distance);
}

// The three fixtures share one material. Match the tube and cover to an active
// emitter within half a model unit (the two adjacent fixtures are 0.8 apart).
float FloodLampIntensity(vec3 position) {
    float radius = 0.5 * length(model[0].xyz);
    for (int i = 0; i < pointLightCount; ++i) {
        vec3 delta = position - pointLightPositions[i];
        if (dot(delta, delta) < radius * radius) return pointLightIntensities[i];
    }
    return 0.0;
}

void main()
{
    vec3 albedo = useCustomMaterial ? baseColor
        : srgbToLinear(texture(material.albedo_1, TexCoords).rgb) * material.baseColorFactor;
    vec3 arm = useCustomMaterial ? vec3(1.0) : texture(material.arm_1, TexCoords).rgb;
    float surfaceRoughness = clamp(useCustomMaterial ? roughness : arm.g * material.roughnessFactor, 0.04, 1.0);
    float surfaceMetallic = clamp(useCustomMaterial ? metallic : arm.b * material.metallicFactor, 0.0, 1.0);

    vec3 geomNormal = normalize(Normal);
    vec3 normal = geomNormal;
    if (!useCustomMaterial && material.hasNormalMap) {
        vec3 tangentNormal = texture(material.normal_1, TexCoords).rgb * 2.0 - 1.0;
        tangentNormal.xy *= material.normalScale;
        normal = normalize(TBN * tangentNormal);
    }
    if (!gl_FrontFacing) {
        geomNormal = -geomNormal;
        normal = -normal;
    }
    surfaceRoughness = FilterSpecularRoughness(normal, surfaceRoughness);

    vec3 lightDir = useDirectionalLight
        ? normalize(sunDirection)
        : normalize(lightPos - FragPos);
    vec3 viewDir = normalize(viewPos - FragPos);

    vec3 radiance = light.intensity;
    if (!useDirectionalLight) {
        float distance = length(lightPos - FragPos);
        radiance *= calculateAttenuation(distance);
    }

    float sunVisibility = EvaluateSurfaceShadow(FragPos, normal, lightDir, viewPos) * SampleContactShadow();
    vec3 directLight = EvaluateDirectPBR(normal, viewDir, lightDir, albedo, surfaceRoughness, surfaceMetallic, radiance) * sunVisibility;
    vec3 pointLight = EvaluatePointLights(normal, geomNormal, viewDir, FragPos, albedo, surfaceRoughness, surfaceMetallic);
    if (penumbraLayer >= 0) {
        FragColor = vec4(pointLight, 1.0);
        return;
    }

    float screenAO = SampleScreenGTAO();
    if (gtaoDebugView) {
        FragColor = vec4(vec3(screenAO), 1.0);
        return;
    }

    float materialAO = useCustomMaterial ? 1.0
        : mix(1.0, texture(material.occlusion_1, TexCoords).r, material.occlusionStrength);
    float combinedAO = min(materialAO, screenAO);
    vec3 aoFactor = useGTAO ? MultiBounceGTAO(combinedAO, albedo) : vec3(materialAO);
    vec3 ambientLight = EvaluateSkyIBL(normal, viewDir, albedo, surfaceRoughness, surfaceMetallic, environmentRotation) * aoFactor;

    vec3 emission = vec3(0.0);
    if (!useCustomMaterial) {
        vec3 texel = srgbToLinear(texture(material.emissive_1, TexCoords).rgb);
        emission = texel * material.emissiveFactor * material.emissiveStrength;
        if (material.isFloodLight || material.isFloodGlass) {
            float intensity = FloodLampIntensity(FragPos);
            // The opaque pass would otherwise hide the tube behind the GLB glass cover.
            if (material.isFloodGlass && intensity > 0.0) discard;
            if (material.isFloodLight) {
                float mask = max(texel.r, max(texel.g, texel.b));
                emission = vec3(mask * material.emissiveStrength * intensity);
            }
        }
    }

    vec3 color = ApplyAerialPerspective(directLight + pointLight + ambientLight + emission, FragPos, viewPos);
    if (!outputLinear) {
        color = color / (color + vec3(1.0));
        color = pow(max(color, vec3(0.0)), vec3(1.0 / 2.2));
    }
    FragColor = vec4(color, 1.0);
}
