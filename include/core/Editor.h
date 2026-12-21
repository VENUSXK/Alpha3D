#pragma once
#include <vector>
#include <string>
#include <utility>

#include <imgui.h>

class GameObject;
class Window;
class Camera;
class Scene;
class SkyAtmosphere;
class SunLight;
class VolumetricCloud;
class RenderProfiler;
class Terrain;
class PostProcess;
class GTAO;
struct PointLight;
class Capture;

namespace rg {
class RenderGraph;
struct RGDebugPreviewState;
}

class Editor {
public:

    void BeginTerrain(Terrain& terrain);

    void Init(Window* window);
    void Update(const Window& window);
    ~Editor();

    void BeginFrame();
    void EndFrame();
    void BeginDetails(GameObject& game_object);
    void BeginHierarchy(Scene& scene);
    std::string GetFont() { return font_name; }
    bool Hover() const;
    bool WantCaptureKeyboard() const;
    void BeginCamera(Camera& camera);
    bool BeginSunLight(SunLight& sunLight);
    void BeginPointLights(std::vector<PointLight>& pointLights, int& penumbraLight);
    bool BeginSkyAtmosphere(SkyAtmosphere& sky);
    bool BeginVolumetricCloud(VolumetricCloud& cloud);
    void BeginGTAO(GTAO& gtao);
    void BeginPostProcess(PostProcess& postProcess);
    void BeginCapture(Capture& capture);
    void BeginRenderGraph(const rg::RenderGraph& graph, rg::RGDebugPreviewState& previewState);
    void BeginPerformance(RenderProfiler& profiler);
    bool HasPerformanceAffectingEdit() const;

private:

    float currentScale = 1.0f;

    std::string font_name;
    ImFont* font_small;
};
