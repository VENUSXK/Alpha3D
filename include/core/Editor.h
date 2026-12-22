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
    void HandleHotkeys(Window& window);
    bool IsUIVisible() const { return m_uiVisible; }
    ~Editor();

    void BeginFrame();
    void EndFrame();

    // Top-right yellow highlighted status overlay (Backend | Resolution | FPS | ms)
    void DrawStatusOverlay(const char* backendLabel, int width, int height, const RenderProfiler& profiler);
    // Draws Capture composition guide lines even when Capture window is collapsed
    void DrawCaptureGuideOverlay(const Capture& capture);

    // Individual panel bodies (when hosted inside their own standalone ImGui windows)
    void DrawPerformanceContent(RenderProfiler& profiler);
    void DrawRenderGraphContent(const rg::RenderGraph& graph, rg::RGDebugPreviewState& previewState);
    void DrawCameraContent(Camera& camera);
    void DrawCaptureContent(Capture& capture);

    void BeginDetails(GameObject& game_object);
    void BeginHierarchy(Scene& scene);
    void BeginScene(Scene& scene);
    std::string GetFont() { return font_name; }
    bool Hover() const;
    bool WantCaptureKeyboard() const;
    void BeginCamera(Camera& camera);
    bool BeginSunLight(SunLight& sunLight);
    void BeginPointLights(std::vector<PointLight>& pointLights, int& penumbraLight, bool* autoNightLights = nullptr, float nightLightFactor = 1.0f);
    bool BeginSkyAtmosphere(SkyAtmosphere& sky);
    bool BeginVolumetricCloud(VolumetricCloud& cloud);
    void BeginGTAO(GTAO& gtao);
    void BeginPostProcess(PostProcess& postProcess);
    void BeginCapture(Capture& capture);
    void BeginRenderGraph(const rg::RenderGraph& graph, rg::RGDebugPreviewState& previewState);
    void BeginPerformance(RenderProfiler& profiler);
    bool HasPerformanceAffectingEdit() const;

private:

    bool m_isVulkan = false;
    bool m_initialized = false;
    bool m_uiVisible = true;
    bool m_prevF1Down = false;
    float currentScale = 1.0f;

    std::string font_name;
    ImFont* font_small = nullptr;
    ImFont* font_overlay = nullptr;
};
