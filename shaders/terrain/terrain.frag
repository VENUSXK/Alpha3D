#version 400 core

#include "common/pbr_brdf.glsl"
#include "common/sky_ibl.glsl"
#include "common/shadow.glsl"
#include "common/point_light.glsl"
#include "common/gtao.glsl"
#include "common/aerial_perspective.glsl"

struct Light {
    vec3 direction;
    vec3 intensity;
};

uniform Light light;
uniform vec3 viewPos;

in vec3 Normal;
in vec3 FragPos;

out vec4 FragColor;

void main()
{
    vec3 normal = normalize(Normal);
    float roughness = FilterSpecularRoughness(normal, 0.9);
    float metallic = 0.0;

    // Procedural dark gray grid across the terrain
    vec2 gridUV = FragPos.xz / 10.0;
    vec2 gridFootprint = max(fwidth(gridUV), vec2(1e-6));
    vec2 lineDistance = abs(fract(gridUV - 0.5) - 0.5) / gridFootprint;
    float gridLine = 1.0 - smoothstep(0.0, 0.8, min(lineDistance.x, lineDistance.y));
    gridLine *= 1.0 - smoothstep(0.1, 0.5, max(gridFootprint.x, gridFootprint.y));
    vec3 albedo = mix(vec3(0.035), vec3(0.065), gridLine);

    vec3 lightDir = normalize(light.direction);
    vec3 viewDir = normalize(viewPos - FragPos);

    float sunVisibility = EvaluateSurfaceShadow(FragPos, normal, lightDir, viewPos) * SampleContactShadow();
    vec3 directLight = EvaluateDirectPBR(normal, viewDir, lightDir, albedo, roughness, metallic, light.intensity) * sunVisibility;
    vec3 pointLight = EvaluatePointLights(normal, normal, viewDir, FragPos, albedo, roughness, metallic);
    if (penumbraLayer >= 0) {
        FragColor = vec4(pointLight, 1.0);
        return;
    }
    float screenAO = SampleScreenGTAO();
    if (gtaoDebugView) {
        FragColor = vec4(vec3(screenAO), 1.0);
        return;
    }
    vec3 aoFactor = useGTAO ? MultiBounceGTAO(screenAO, albedo) : vec3(1.0);
    vec3 ambientLight = EvaluateSkyIBL(normal, viewDir, albedo, roughness, metallic, mat3(1.0)) * aoFactor;

    vec3 color = ApplyAerialPerspective(directLight + pointLight + ambientLight, FragPos, viewPos);
    FragColor = vec4(color, 1.0);
}
