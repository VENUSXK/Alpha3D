#pragma once

#include "renderer/Model.h"
#include "renderer/Shader.h"

class Scene;
class Camera;
class RenderProfiler;
class SkyAtmosphere;
class SunLight;

class IBL {
public:
    static constexpr int SKY_IBL_SLICES = 24;
    static constexpr float SKY_IBL_MIN_LATITUDE = -5.0f;
    static constexpr float SKY_IBL_MAX_LATITUDE = 90.0f;

    unsigned int envCubemap = 0;
    unsigned int irradianceMap = 0;
    unsigned int prefilterMap = 0;
    unsigned int brdfLUTTexture = 0;
    unsigned int skyIrradianceArray = 0;
    unsigned int skyPrefilterArray = 0;
    unsigned int ltc1Texture = 0;
    unsigned int ltc2Texture = 0;

    void Render(Scene& scene, Camera& camera, RenderProfiler& profiler);
    void RenderSkyAtmosphereTable(SkyAtmosphere& atmosphere, const SunLight& referenceSun, Camera& camera, RenderProfiler& profiler);
    void Bind(Shader& shader, const SunLight& sunLight) const;
    void BindSkyIrradianceArray(unsigned int slot) const;
    static float LatitudeToSlice(float latitude);
    static float SliceToLatitude(int sliceIndex);

    IBL() = default;
    ~IBL();

    IBL(const IBL&) = delete;
    IBL& operator=(const IBL&) = delete;

    void MarkDirty() { dirty = true; }
    bool IsDirty() const { return dirty; }
    void MarkSkyTableDirty() { skyTableDirty = true; }
    bool IsSkyTableDirty() const { return skyTableDirty; }
private:

    bool dirty = true;
    bool skyTableDirty = true;
    float bakedSkyReferenceIntensity = 10.0f;
    Model cubeModel = Model::Cube();

    Shader irradiance_shader{ "shaders/pbr/irradiance_convolution.vert", "shaders/pbr/irradiance_convolution.frag" };
    Shader prefilter_shader{ "shaders/pbr/prefilter_convolution.vert", "shaders/pbr/prefilter_convolution.frag" };
    Shader brdf_integrate_shader{ "shaders/pbr/brdf_integrate.vert", "shaders/pbr/brdf_integrate.frag" };

    unsigned int captureFBO = 0;
    unsigned int captureRBO = 0;
};
