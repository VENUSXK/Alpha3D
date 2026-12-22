#define _CRT_SECURE_NO_WARNINGS
#define STBI_MSC_SECURE_CRT

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cmath>
#include <cstring>
#include <string>

#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "core/Config.h"
#include "core/Editor.h"
#include "core/Log.h"
#include "core/Time.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/Capture.h"
#include "renderer/PostProcess.h"
#include "renderer/Texture.h"
#include "rendergraph/RenderGraph.h"
#include "rendergraph/RenderGraphDebugPreview.h"
#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"
#include "rhi/RHIResources.h"
#include "scene/Scene.h"
#include "utils/RegressionSuite.h"
#include "utils/RenderProfiler.h"
#include "../rhi/vulkan/VKDevice.h"

int main(int argc, char** argv)
{
    Log::Init();

    std::string captureSuiteDir;
    bool verifyRenderGraph = false;
    bool dumpGraphFirstSteadyFrame = false;
    rhi::BackendType backend = rhi::BackendType::OpenGL;
    int vkSmokeFrames = -1;
#ifdef _DEBUG
    bool enableValidation = true;
#else
    bool enableValidation = false;
#endif

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--compare-suite") == 0 && i + 2 < argc) {
            int maxDiff = 0;
            if (i + 3 < argc) maxDiff = std::atoi(argv[i + 3]);
            return RegressionSuite::RunCompareSuite(argv[i + 1], argv[i + 2], maxDiff);
        }
        if (std::strcmp(argv[i], "--capture-suite") == 0 && i + 1 < argc) {
            captureSuiteDir = argv[++i];
        }
        if (std::strcmp(argv[i], "--verify-rg") == 0) {
            verifyRenderGraph = true;
        }
        if (std::strcmp(argv[i], "--dump-rg") == 0) {
            dumpGraphFirstSteadyFrame = true;
        }
        if (std::strcmp(argv[i], "--backend=vk") == 0 || std::strcmp(argv[i], "--backend=vulkan") == 0) {
            backend = rhi::BackendType::Vulkan;
        }
        if (std::strcmp(argv[i], "--backend=gl") == 0 || std::strcmp(argv[i], "--backend=opengl") == 0) {
            backend = rhi::BackendType::OpenGL;
        }
        if (std::strcmp(argv[i], "--vk-smoke-frames") == 0 && i + 1 < argc) {
            vkSmokeFrames = std::atoi(argv[++i]);
        }
        if (std::strcmp(argv[i], "--validation") == 0) {
            enableValidation = true;
        }
    }

    Config::Load("config/engine.toml");
    const auto& config = Config::Get();

    const bool isVulkan = (backend == rhi::BackendType::Vulkan);
    const bool headlessMode = !captureSuiteDir.empty() || verifyRenderGraph;
    const std::string windowTitle = isVulkan
        ? (config.window.title + " [Vulkan 1.4]")
        : (config.window.title + " [OpenGL 4.6]");

    Window window;
    window.Init(config.window.width, config.window.height, config.window.monitorCenterX,
        config.window.monitorCenterY, config.window.hasMonitorCenter, windowTitle, !headlessMode, backend);
    if (!window.GetGLFWWindow()) return -1;

    window.SetResizeCallback([](int w, int h) {
        if (rhi::HasDevice()) {
            rhi::GetDevice().OnResize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        }
    });

    if (!rhi::InitDevice(backend, enableValidation, window.GetGLFWWindow())) {
        LOG_ERROR("Failed to initialize RHI device ({})", isVulkan ? "Vulkan 1.4" : "OpenGL 4.6");
        return -1;
    }

    int exitCode = 0;
    {
        rhi::RHIDevice& device = rhi::GetDevice();
        rhi::RHICommandList& cmd = device.GetImmediateCommandList();
        rhi::vk::VKDevice* vkDev = isVulkan ? rhi::vk::GetVKDevice() : nullptr;

        Editor editor;
        editor.Init(&window);

        Scene scene;
        RenderProfiler profiler;
        {
            cmd.Begin();
            {
                A3_PROFILE_PASS(profiler, "One-time/Initial Scene Load");
                scene.Load(window);
            }
            cmd.End();
            device.Submit(cmd);
        }

        Camera camera(config.renderer.fov, window, glm::vec3(10.0f, 7.0f, 13.0f), glm::vec3(-11.7f, -5.3f, -14.5f), 0.0f);
        window.SetCamera(&camera);
        PostProcess postProcess;
        Capture capture;
        rg::RenderGraph renderGraph;
        rg::RenderGraphDebugPreview debugPreview;
        rg::RGDebugPreviewState debugPreviewState;

        if (headlessMode) {
            cmd.Begin();
            bool ok = true;
            if (!captureSuiteDir.empty()) {
                ok = RegressionSuite::RunCaptureSuite(captureSuiteDir, scene, camera, postProcess, profiler) && ok;
            }
            if (verifyRenderGraph) {
                ok = RegressionSuite::RunRenderGraphVerification(scene, camera, postProcess, profiler) && ok;
            }
            cmd.End();
            device.Submit(cmd);

            device.WaitIdle();
            if (vkSmokeFrames > 0) {
                auto stats = profiler.GetStats();
                std::sort(stats.begin(), stats.end(), [](const auto& a, const auto& b) {
                    return a.averageGpuMs > b.averageGpuMs;
                });
                LOG_INFO("[Profiler] Avg Wall: {:.2f} ms ({:.1f} FPS) | Avg GPU: {:.2f} ms | Top passes:",
                    profiler.GetAverageWallFrameMs(),
                    profiler.GetAverageWallFrameMs() > 0.0 ? 1000.0 / profiler.GetAverageWallFrameMs() : 0.0,
                    profiler.GetAverageFrameGpuMs());
                for (size_t i = 0; i < std::min<size_t>(stats.size(), 10); ++i) {
                    LOG_INFO("  {:<36} CPU {:6.3f} ms | GPU {:6.3f} ms ({} samples)",
                        stats[i].name, stats[i].averageCpuMs, stats[i].averageGpuMs, stats[i].gpuSamples);
                }
            }
            debugPreview.Shutdown();
            renderGraph.Shutdown();
            scene.Unload();
            profiler.Shutdown();
            exitCode = ok ? 0 : 1;
        } else {
            uint32_t frameCounter = 0;
            while (!window.ShouldClose()) {
                if (vkSmokeFrames > 0 && static_cast<int>(frameCounter) >= vkSmokeFrames) {
                    break;
                }

                int framebufferWidth = 0, framebufferHeight = 0;
                glfwGetFramebufferSize(window.GetGLFWWindow(), &framebufferWidth, &framebufferHeight);

                // Run offscreen Capture outside the Swapchain frame scope so Vulkan ReadTextureData flushes cleanly
                if (capture.HasPendingRequest() && framebufferWidth > 0 && framebufferHeight > 0) {
                    cmd.Begin();
                    capture.CaptureFrame(scene, camera, postProcess, profiler, framebufferWidth, framebufferHeight);
                    cmd.End();
                    device.Submit(cmd);
                }

                device.BeginFrame();
                if (isVulkan && (!vkDev || !vkDev->HasActiveSwapchainFrame())) {
                    window.Update();
                    continue;
                }

                cmd.Begin();
                profiler.BeginFrame();
                Time::Update();
                if (scene.GetSunLight().UpdateCycle(Time::DeltaTime())) {
                    scene.GetAtmosphere().MarkSunDirty();
                }
                editor.Update(window);
                editor.HandleHotkeys(window);
                editor.BeginFrame();

                window.ProcessKeyboardInput();
                camera.ProcessEditorInput(&window, !editor.Hover() && !editor.WantCaptureKeyboard());

                if (framebufferWidth > 0 && framebufferHeight > 0) {
                    camera.SetProjection(camera.GetFov(), static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight));
                    const glm::mat4 unjitteredProjection = camera.GetProjection();
                    if (postProcess.enableTAA) {
                        glm::mat4 jitteredProjection = unjitteredProjection;
                        const glm::vec2 jitterNDC = postProcess.GetTAAJitterNDC(framebufferWidth, framebufferHeight);
                        jitteredProjection[2][0] += jitterNDC.x;
                        jitteredProjection[2][1] += jitterNDC.y;
                        camera.SetProjection(jitteredProjection);
                    }

                    renderGraph.BeginFrame();
                    scene.BuildRenderGraph(
                        renderGraph,
                        camera,
                        postProcess,
                        static_cast<uint32_t>(framebufferWidth),
                        static_cast<uint32_t>(framebufferHeight),
                        /*allowTAA=*/true,
                        unjitteredProjection
                    );
                    debugPreview.AddPass(
                        renderGraph,
                        debugPreviewState,
                        static_cast<uint32_t>(framebufferWidth),
                        static_cast<uint32_t>(framebufferHeight)
                    );
                    renderGraph.Compile();

                    if (debugPreviewState.dumpGraphNextFrame || (dumpGraphFirstSteadyFrame && frameCounter == 1)) {
                        renderGraph.DumpGraphToLog();
                        debugPreviewState.dumpGraphNextFrame = false;
                    }

                    renderGraph.Execute(cmd, &profiler);
                    camera.SetProjection(unjitteredProjection);
                }

                auto drawEditorPanel = [&]() {
                    A3_PROFILE_PASS(profiler, "Editor UI");
                    if (editor.IsUIVisible()) {
                        const char* backendLabel = isVulkan ? "vulkan1.4" : "opengl4.6";
                        editor.DrawStatusOverlay(backendLabel, framebufferWidth, framebufferHeight, profiler);
                        editor.DrawCaptureGuideOverlay(capture);

                        const float uiScale = std::max(window.GetCurrentScale(), 1.0f);
                        const float pad = 12.0f * uiScale;
                        const float rowStep = 28.0f * uiScale;
                        const float mainPanelW = 420.0f * uiScale;
                        const float sideColX = pad + mainPanelW + pad;

                        // Main panel: expanded by default on first launch; all panels persist position/size/state via imgui.ini
                        ImGui::SetNextWindowPos(ImVec2(pad, pad), ImGuiCond_FirstUseEver);
                        ImGui::SetNextWindowSize(ImVec2(mainPanelW, 620.0f * uiScale), ImGuiCond_FirstUseEver);
                        ImGui::SetNextWindowCollapsed(false, ImGuiCond_FirstUseEver);
                        if (ImGui::Begin("features")) {
                            scene.RenderFeaturesEditor(editor, postProcess);
                            if (editor.HasPerformanceAffectingEdit()) profiler.ResetFrameHistory();
                        }
                        ImGui::End();

                        auto setupSecondaryPanel = [&](int slotIndex, float w, float h) {
                            ImGui::SetNextWindowPos(ImVec2(sideColX, pad + rowStep * static_cast<float>(slotIndex)), ImGuiCond_FirstUseEver);
                            ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
                            ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);
                        };

                        // studio: unified scene (go selector + properties) + camera + capture
                        setupSecondaryPanel(0, 380.0f * uiScale, 520.0f * uiScale);
                        if (ImGui::Begin("studio")) {
                            scene.RenderSceneEditor(editor);
                            editor.BeginCamera(camera);
                            if (ImGui::CollapsingHeader("capture", ImGuiTreeNodeFlags_DefaultOpen)) {
                                editor.DrawCaptureContent(capture);
                            }
                        }
                        ImGui::End();

                        setupSecondaryPanel(1, 520.0f * uiScale, 420.0f * uiScale);
                        if (ImGui::Begin("performance")) {
                            editor.DrawPerformanceContent(profiler);
                        }
                        ImGui::End();

                        setupSecondaryPanel(2, 460.0f * uiScale, 420.0f * uiScale);
                        if (ImGui::Begin("rendergraph")) {
                            editor.DrawRenderGraphContent(renderGraph, debugPreviewState);
                        }
                        ImGui::End();
                    }
                    editor.EndFrame();
                };

                if (isVulkan) {
                    // Record ImGui Dynamic Rendering & frame-end timestamp onto Swapchain BEFORE cmd.End()
                    drawEditorPanel();
                    profiler.EndFrame();
                    cmd.End();
                    device.Submit(cmd);
                    device.EndFrame();
                    window.Update();
                } else {
                    cmd.End();
                    device.Submit(cmd);
                    drawEditorPanel();
                    {
                        A3_PROFILE_PASS(profiler, "Present");
                        window.Update();
                    }
                    profiler.EndFrame();
                    device.EndFrame();
                }

                ++frameCounter;
            }

            device.WaitIdle();
            if (vkSmokeFrames > 0) {
                auto stats = profiler.GetStats();
                std::sort(stats.begin(), stats.end(), [](const auto& a, const auto& b) {
                    return a.averageGpuMs > b.averageGpuMs;
                });
                LOG_INFO("[Profiler] Avg Wall: {:.2f} ms ({:.1f} FPS) | Avg GPU: {:.2f} ms | Top passes:",
                    profiler.GetAverageWallFrameMs(),
                    profiler.GetAverageWallFrameMs() > 0.0 ? 1000.0 / profiler.GetAverageWallFrameMs() : 0.0,
                    profiler.GetAverageFrameGpuMs());
                for (size_t i = 0; i < std::min<size_t>(stats.size(), 10); ++i) {
                    LOG_INFO("  {:<36} CPU {:6.3f} ms | GPU {:6.3f} ms ({} samples)",
                        stats[i].name, stats[i].averageCpuMs, stats[i].averageGpuMs, stats[i].gpuSamples);
                }
            }
            debugPreview.Shutdown();
            renderGraph.Shutdown();
            scene.Unload();
            profiler.Shutdown();
            if (isVulkan) {
                LOG_INFO("[Vulkan M5] Clean exit after {} full-scene frames", frameCounter);
            }
        }

        DefaultTextures::Shutdown();
    }

    rhi::ShutdownDevice();
    return exitCode;
}
