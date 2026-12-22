#pragma once

#include <cstdint>

// Centralized texture binding slot registry for M2 (eliminates hardcoded 0-17 magic slots).
// In M3 (Slang toolchain), these bindings map directly to [[vk::binding(slot, set)]] reflection.
namespace ShaderBindings {

// Main PBR & Terrain forward shading pass (pbr_ibl_test.frag / terrain.frag)
namespace MainPass {
    constexpr uint32_t kSkyIrradianceArray   = 0;
    constexpr uint32_t kSkyPrefilterArray    = 1;
    constexpr uint32_t kBrdfLUT              = 2;
    constexpr uint32_t kMaterialAlbedo       = 3;
    constexpr uint32_t kMaterialNormal       = 4;
    constexpr uint32_t kMaterialARM          = 5;
    constexpr uint32_t kMaterialEmissive     = 6;
    constexpr uint32_t kSpotShadowRaw        = 7;
    constexpr uint32_t kLTC1                 = 8;
    constexpr uint32_t kLTC2                 = 9;
    constexpr uint32_t kMaterialOcclusion    = 10;
    constexpr uint32_t kCloudLowFreqNoise    = 11;
    constexpr uint32_t kAerialPerspective    = 12;
    constexpr uint32_t kSurfaceShadowCSM     = 13;
    constexpr uint32_t kCloudWeatherMap      = 14;
    constexpr uint32_t kCloudHeightLUT       = 15;
    constexpr uint32_t kSpotShadowCompare    = 16;
    constexpr uint32_t kGTAO                 = 17;
} // namespace MainPass

namespace SkyPass {
    constexpr uint32_t kTransmittanceLUT     = 0;
    constexpr uint32_t kSkyViewLUT           = 1;
    constexpr uint32_t kTerrainShadow        = 2;
    constexpr uint32_t kCloudShadowCSM       = 3;
    constexpr uint32_t kMultiScatteringLUT   = 4;
} // namespace SkyPass

namespace CloudPass {
    constexpr uint32_t kLowFreqNoise3D       = 0;
    constexpr uint32_t kHighFreqNoise3D      = 1;
    constexpr uint32_t kWeatherMap2D         = 2;
    constexpr uint32_t kHeightLUT2D          = 3;
    constexpr uint32_t kAerialPerspective3D  = 4;
    constexpr uint32_t kSkyIrradianceArray   = 5;
    constexpr uint32_t kSceneDepth           = 6;
    constexpr uint32_t kCompositeCloudHalf   = 0;
    constexpr uint32_t kCompositeSceneDepth  = 1;
} // namespace CloudPass

namespace GodRaysPass {
    constexpr uint32_t kSceneDepth           = 0;
    constexpr uint32_t kCloudShadowCSM       = 1;
    constexpr uint32_t kTerrainShadow        = 2;
    constexpr uint32_t kSpotShadowArray      = 3;
    constexpr uint32_t kCompositeHalfInput   = 0;
} // namespace GodRaysPass

namespace GTAOPass {
    constexpr uint32_t kHorizonSceneDepth    = 0;
    constexpr uint32_t kBlurAOInput          = 0;
    constexpr uint32_t kBlurSceneDepth       = 1;
} // namespace GTAOPass

namespace PostPass {
    constexpr uint32_t kTAACurrentColor      = 0;
    constexpr uint32_t kTAAHistoryColor      = 1;
    constexpr uint32_t kTAASceneDepth        = 2;
    constexpr uint32_t kBloomSrc             = 0;
    constexpr uint32_t kTonemapSceneHDR      = 0;
    constexpr uint32_t kTonemapBloom         = 1;
} // namespace PostPass

} // namespace ShaderBindings
