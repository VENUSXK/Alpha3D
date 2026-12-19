#include "common/pbr_brdf.glsl"

uniform samplerCubeArray skyIrradianceArray;
uniform samplerCubeArray skyPrefilterArray;
uniform sampler2D        brdfLUT;
uniform float skyIblSlice0;
uniform float skyIblSlice1;
uniform float skyIblBlend;
uniform mat3  skyIblRotation;
uniform vec3  skyIblScale;

uniform float moonIblSlice0;
uniform float moonIblSlice1;
uniform float moonIblBlend;
uniform mat3  moonIblRotation;
uniform vec3  moonIblScale;

vec3 EvaluateSkyIBL(
    vec3 normal,
    vec3 viewDir,
    vec3 albedo,
    float roughness,
    float metallic,
    mat3 envRotation
) {
    float NdotV = max(dot(normal, viewDir), 0.0);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    vec3 kS = fresnelSchlickRoughness(NdotV, F0, roughness);
    vec3 kD = (1.0 - kS) * (1.0 - metallic);

    vec3 reflectDir = reflect(-viewDir, normal);
    const float MAX_REFLECTION_LOD = 4.0;
    float reflectionLod = roughness * MAX_REFLECTION_LOD;

    vec3 irradiance = vec3(0.0);
    vec3 prefilteredColor = vec3(0.0);

    if (dot(skyIblScale, vec3(1.0)) > 1e-5) {
        vec3 envNormal = normalize(skyIblRotation * (envRotation * normal));
        vec3 envReflect = normalize(skyIblRotation * (envRotation * reflectDir));
        vec3 irr0 = texture(skyIrradianceArray, vec4(envNormal, skyIblSlice0)).rgb;
        vec3 irr1 = texture(skyIrradianceArray, vec4(envNormal, skyIblSlice1)).rgb;
        irradiance += mix(irr0, irr1, skyIblBlend) * skyIblScale;

        vec3 pre0 = textureLod(skyPrefilterArray, vec4(envReflect, skyIblSlice0), reflectionLod).rgb;
        vec3 pre1 = textureLod(skyPrefilterArray, vec4(envReflect, skyIblSlice1), reflectionLod).rgb;
        prefilteredColor += mix(pre0, pre1, skyIblBlend) * skyIblScale;
    }

    if (dot(moonIblScale, vec3(1.0)) > 1e-5) {
        vec3 moonNormal = normalize(moonIblRotation * (envRotation * normal));
        vec3 moonReflect = normalize(moonIblRotation * (envRotation * reflectDir));
        vec3 mIrr0 = texture(skyIrradianceArray, vec4(moonNormal, moonIblSlice0)).rgb;
        vec3 mIrr1 = texture(skyIrradianceArray, vec4(moonNormal, moonIblSlice1)).rgb;
        irradiance += mix(mIrr0, mIrr1, moonIblBlend) * moonIblScale;

        vec3 mPre0 = textureLod(skyPrefilterArray, vec4(moonReflect, moonIblSlice0), reflectionLod).rgb;
        vec3 mPre1 = textureLod(skyPrefilterArray, vec4(moonReflect, moonIblSlice1), reflectionLod).rgb;
        prefilteredColor += mix(mPre0, mPre1, moonIblBlend) * moonIblScale;
    }

    vec3 diffuse = irradiance * albedo;
    vec2 envBRDF = textureLod(brdfLUT, vec2(NdotV, roughness), 0.0).rg;
    vec3 specular = prefilteredColor * (kS * envBRDF.x + envBRDF.y);

    return kD * diffuse + specular;
}
