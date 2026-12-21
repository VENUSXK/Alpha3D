#define _CRT_SECURE_NO_WARNINGS
#define STBI_MSC_SECURE_CRT

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cstring>
#include <string>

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

int main(int argc, char** argv)
{
    Log::Init();

    std::string captureSuiteDir;
    bool verifyRenderGraph = false;
    bool dumpGraphFirstSteadyFrame = false;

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
    }

    Config::Load("config/engine.toml");
    const auto& config = Config::Get();

    const bool headlessMode = !captureSuiteDir.empty() || verifyRenderGraph;
    Window window;
    window.Init(config.window.width, config.window.height, config.window.monitorCenterX,
        config.window.monitorCenterY, config.window.hasMonitorCenter, config.window.title, !headlessMode);
    if (!window.GetGLFWWindow()) return -1;

    if (!rhi::InitDevice(rhi::BackendType::OpenGL, true)) {
        LOG_ERROR("Failed to initialize RHI OpenGL 4.6 device");
        return -1;
    }

    int exitCode = 0;
    {
        rhi::RHIDevice& device = rhi::GetDevice();
        rhi::RHICommandList& cmd = device.GetImmediateCommandList();

        Editor editor;
        editor.Init(&window);

        Scene scene;
        RenderProfiler profiler;
        {
            cmd.Begin();
            A3_PROFILE_PASS(profiler, "One-time/Initial Scene Load");
            scene.Load(window);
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

            debugPreview.Shutdown();
            renderGraph.Shutdown();
            scene.Unload();
            profiler.Shutdown();
            exitCode = ok ? 0 : 1;
        } else {
            uint32_t frameCounter = 0;
            while (!window.ShouldClose()) {
                device.BeginFrame();
                cmd.Begin();
                profiler.BeginFrame();
                Time::Update();
                editor.Update(window);
                editor.BeginFrame();

                int framebufferWidth = 0, framebufferHeight = 0;
                glfwGetFramebufferSize(window.GetGLFWWindow(), &framebufferWidth, &framebufferHeight);
                camera.ProcessEditorInput(&window, !editor.Hover() && !editor.WantCaptureKeyboard());

                if (framebufferWidth > 0 && framebufferHeight > 0) {
                    if (capture.HasPendingRequest()) {
                        capture.CaptureFrame(scene, camera, postProcess, profiler, framebufferWidth, framebufferHeight);
                    }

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
                    ++frameCounter;
                }

                cmd.End();
                device.Submit(cmd);

                // Editor (ImGui renders on top of default backbuffer)
                {
                    A3_PROFILE_PASS(profiler, "Editor UI");
                    ImGui::SetNextWindowSize(ImVec2(520.0f, 760.0f), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Editor")) {
                        editor.BeginPerformance(profiler);
                        editor.BeginRenderGraph(renderGraph, debugPreviewState);
                        editor.BeginCamera(camera);
                        editor.BeginPostProcess(postProcess);
                        editor.BeginCapture(capture);
                        scene.RenderEditor(editor);
                        if (editor.HasPerformanceAffectingEdit()) profiler.ResetFrameHistory();
                    }
                    ImGui::End();
                    editor.EndFrame();
                }

                {
                    A3_PROFILE_PASS(profiler, "Present");
                    window.Update();
                }
                profiler.EndFrame();
                device.EndFrame();
            }

            debugPreview.Shutdown();
            renderGraph.Shutdown();
            scene.Unload();
            profiler.Shutdown();
        }

        DefaultTextures::Shutdown();
    }

    rhi::ShutdownDevice();
    return exitCode;
}
