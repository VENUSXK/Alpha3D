#pragma once

#include <cstdint>
#include <glm/glm.hpp>

// Shared C++ std140-aligned mirrors of Slang ConstantBuffer & PushConstant structs
// (defined in shaders_slang/common/{sky_ibl,surface_shadow,point_light,gtao_sampling,aerial_perspective,scene_frame}.slang)

struct alignas(16) SkyIBLParamsGPU {
    glm::mat4 skyRotation{ 1.0f };
    glm::mat4 moonRotation{ 1.0f };
    glm::vec3 skyScale{ 0.0f };
    float skySlice0 = 0.0f;
    float skySlice1 = 0.0f;
    float skyBlend = 0.0f;
    float moonSlice0 = 0.0f;
    float moonSlice1 = 0.0f;
    glm::vec3 moonScale{ 0.0f };
    float moonBlend = 0.0f;
};
static_assert(sizeof(SkyIBLParamsGPU) == 176, "SkyIBLParamsGPU must match Slang std140 layout");

struct alignas(16) SurfaceShadowParamsGPU {
    glm::mat4 viewProjections[4]{ glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f) };
    glm::vec4 splits{ 30.0f, 120.0f, 500.0f, 2500.0f };
    glm::vec4 texelSizes{ 1.0f };
    glm::vec4 depthRanges{ 1.0f };
    int32_t useSurfaceShadow = 1;
    int32_t usePCSS = 1;
    float pcssLightSize = 0.03f;
    int32_t frameIndex = 0;
};
static_assert(sizeof(SurfaceShadowParamsGPU) == 320, "SurfaceShadowParamsGPU must match Slang std140 layout");

struct alignas(16) AnalyticCloudShadowParamsGPU {
    glm::mat4 volumeInverseModel{ 1.0f };
    glm::vec4 stratusProfile{ 0.0f };
    glm::vec4 stratocumulusProfile{ 0.0f };
    glm::vec4 cumulusProfile{ 0.0f };
    glm::vec3 sunDir{ 0.0f, 1.0f, 0.0f };
    float shadowStrength = 0.0f;
    glm::vec3 windDirection{ 0.0f, 0.0f, 1.0f };
    float groundShadowScale = 0.0f;
    float groundShadowThreshold = 0.0f;
    float groundShadowMin = 0.0f;
    float volumeCenterY = 0.0f;
    float volumeHeight = 1.0f;
    float effectiveExtinction = 0.0f;
    float topOffset = 0.0f;
    float anvilBias = 0.0f;
    float coverageBlend = 0.5f;
    float coverageBlendAmplitude = 0.0f;
    float coverageBlendSpeed = 1.0f;
    float lowFreqNoiseScale = 2000.0f;
    float cloudMapScale = 10000.0f;
    float windSpeed = 0.0f;
    float noiseSpeed = 0.0f;
    float time = 0.0f;
    int32_t enabled = 0;
    int32_t animateCoverageBlend = 0;
    int32_t useLowFreqNoise = 1;
    int32_t useHeightProfile = 1;
    int32_t useBaseReduction = 1;
};
static_assert(sizeof(AnalyticCloudShadowParamsGPU) == 224, "AnalyticCloudShadowParamsGPU must match Slang std140 layout");

struct alignas(16) SpotLightGPU {
    glm::mat4 shadowViewProjection{ 1.0f };
    glm::vec4 positionAndRange{ 0.0f };
    glm::vec4 rightAndIntensity{ 0.0f };
    glm::vec4 upAndPad{ 0.0f };
    glm::vec4 directionAndPad{ 0.0f };
    glm::vec4 barnTanAndPad{ 0.0f };
    glm::vec4 colorAndPad{ 0.0f };
    glm::vec4 shadowParams{ 0.0f };
    glm::vec4 corners[4]{ glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f) };
};
static_assert(sizeof(SpotLightGPU) == 240, "SpotLightGPU must match Slang std140 layout");

struct alignas(16) PointLightsParamsGPU {
    SpotLightGPU lights[3]{};
    int32_t pointLightCount = 0;
    int32_t useSpotShadows = 0;
    int32_t penumbraLayer = -1;
    int32_t frameIndex = 0;
};
static_assert(sizeof(PointLightsParamsGPU) == 736, "PointLightsParamsGPU must match Slang std140 layout");

struct alignas(16) GTAOSamplingParamsGPU {
    glm::vec2 viewportSize{ 1.0f, 1.0f };
    int32_t useGTAO = 0;
    int32_t useContactShadows = 0;
    int32_t multiBounce = 1;
    int32_t debugView = 0;
    glm::vec2 _pad{ 0.0f };
};
static_assert(sizeof(GTAOSamplingParamsGPU) == 32, "GTAOSamplingParamsGPU must match Slang std140 layout");

struct alignas(16) AerialPerspectiveParamsGPU {
    glm::vec2 viewportSize{ 1.0f, 1.0f };
    float maxDistance = 40000.0f;
    float distanceScale = 1.0f;
    int32_t sliceCount = 32;
    int32_t enabled = 0;
    glm::vec2 _pad{ 0.0f };
};
static_assert(sizeof(AerialPerspectiveParamsGPU) == 32, "AerialPerspectiveParamsGPU must match Slang std140 layout");

struct alignas(16) SceneFrameUBO {
    glm::mat4 view{ 1.0f };
    glm::mat4 projection{ 1.0f };
    glm::mat4 environmentRotation{ 1.0f };
    glm::vec3 viewPos{ 0.0f };
    float groundIntersectionAngle = 0.0f;
    glm::vec3 sunDirection{ 0.0f, 1.0f, 0.0f };
    int32_t outputLinear = 1;
    glm::vec3 lightIntensity{ 1.0f };
    int32_t useDirectionalLight = 1;
    glm::vec3 lightPos{ 0.0f };
    float _pad0 = 0.0f;
    SkyIBLParamsGPU skyIBL{};
    SurfaceShadowParamsGPU surfaceShadow{};
    AnalyticCloudShadowParamsGPU analyticCloud{};
    PointLightsParamsGPU pointLights{};
    GTAOSamplingParamsGPU gtao{};
    AerialPerspectiveParamsGPU aerial{};
};
static_assert(sizeof(SceneFrameUBO) == 1776, "SceneFrameUBO must match Slang std140 layout");

struct alignas(16) ObjectPushData {
    glm::mat4 model{ 1.0f };
    glm::mat4 normalMatrix{ 1.0f };
};
static_assert(sizeof(ObjectPushData) == 128 && sizeof(ObjectPushData) <= 128, "ObjectPushData must fit 128B PushConstant limit");

struct alignas(16) MeshMaterialUBO {
    glm::vec3 baseColorFactor{ 1.0f };
    float roughnessFactor = 1.0f;
    glm::vec3 emissiveFactor{ 0.0f };
    float metallicFactor = 1.0f;
    float emissiveStrength = 1.0f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    int32_t isFloodLight = 0;
    int32_t isFloodGlass = 0;
    int32_t hasNormalMap = 0;
    int32_t useCustomMaterial = 0;
    int32_t _pad0 = 0;
};
static_assert(sizeof(MeshMaterialUBO) == 64, "MeshMaterialUBO must match Slang std140 layout");

struct alignas(16) ShadowPassUBO {
    glm::mat4 shadowViewProjection{ 1.0f };
    glm::vec4 spotEmitter{ 0.0f };
};
static_assert(sizeof(ShadowPassUBO) == 80, "ShadowPassUBO must match Slang std140 layout");

struct alignas(16) ShadowPushData {
    glm::mat4 model{ 1.0f };
    int32_t isFloodGlass = 0;
    int32_t _pad0 = 0;
    int32_t _pad1 = 0;
    int32_t _pad2 = 0;
};
static_assert(sizeof(ShadowPushData) == 80 && sizeof(ShadowPushData) <= 128, "ShadowPushData size check");
