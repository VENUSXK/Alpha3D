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
#include "core/Viewport.h"
#include "core/Window.h"
#include "renderer/Camera.h"
#include "renderer/Capture.h"
#include "renderer/PostProcess.h"
#include "renderer/Texture.h"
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
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--compare-suite") == 0 && i + 2 < argc) {
            int maxDiff = 0;
            if (i + 3 < argc) maxDiff = std::atoi(argv[i + 3]);
            return RegressionSuite::RunCompareSuite(argv[i + 1], argv[i + 2], maxDiff);
        }
        if (std::strcmp(argv[i], "--capture-suite") == 0 && i + 1 < argc) {
            captureSuiteDir = argv[++i];
        }
    }

    Config::Load("config/engine.toml");
    const auto& config = Config::Get();

    const bool headlessSuite = !captureSuiteDir.empty();
    Window window;
    window.Init(config.window.width, config.window.height, config.window.monitorCenterX,
        config.window.monitorCenterY, config.window.hasMonitorCenter, config.window.title, !headlessSuite);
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
        Viewport hdrViewport;
        hdrViewport.Init(static_cast<float>(config.window.width), static_cast<float>(config.window.height));
        PostProcess postProcess;
        Capture capture;

        if (headlessSuite) {
            cmd.Begin();
            const bool ok = RegressionSuite::RunCaptureSuite(captureSuiteDir, scene, camera, postProcess, profiler);
            cmd.End();
            device.Submit(cmd);
            scene.Unload();
            profiler.Shutdown();
            exitCode = ok ? 0 : 1;
        } else {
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
                    A3_PROFILE_PASS(profiler, "Scene");
                    camera.SetProjection(camera.GetFov(), static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight));
                    const glm::mat4 unjitteredProjection = camera.GetProjection();
                    if (postProcess.enableTAA) {
                        glm::mat4 jitteredProjection = unjitteredProjection;
                        const glm::vec2 jitterNDC = postProcess.GetTAAJitterNDC(framebufferWidth, framebufferHeight);
                        jitteredProjection[2][0] += jitterNDC.x;
                        jitteredProjection[2][1] += jitterNDC.y;
                        camera.SetProjection(jitteredProjection);
                    }

                    hdrViewport.Resize(static_cast<float>(framebufferWidth), static_cast<float>(framebufferHeight));
                    scene.Render(camera, profiler, hdrViewport);
                    camera.SetProjection(unjitteredProjection);

                    const rhi::TextureHandle resolvedHdrTexture = postProcess.ResolveTAA(
                        hdrViewport.GetColorTexture(),
                        hdrViewport.GetDepthTexture(),
                        unjitteredProjection,
                        camera.GetView(),
                        camera.GetPosition(),
                        framebufferWidth,
                        framebufferHeight
                    );

                    if (capture.HasPendingRequest()) {
                        capture.CaptureFrame(scene, camera, postProcess, profiler, framebufferWidth, framebufferHeight);
                    }

                    rhi::RenderingAttachmentDesc backbufferColor{};
                    backbufferColor.loadOp = rhi::LoadOp::Clear;
                    backbufferColor.storeOp = rhi::StoreOp::Store;
                    backbufferColor.clearColor = { 0.0f, 0.0f, 0.0f, 1.0f };

                    rhi::RenderingAttachmentDesc backbufferDepth{};
                    backbufferDepth.loadOp = rhi::LoadOp::Clear;
                    backbufferDepth.storeOp = rhi::StoreOp::DontCare;
                    backbufferDepth.clearDepth = 1.0f;

                    rhi::RenderingInfo swapchainTarget{};
                    swapchainTarget.targetSwapchain = true;
                    swapchainTarget.renderArea = {
                        0, 0,
                        static_cast<uint32_t>(framebufferWidth),
                        static_cast<uint32_t>(framebufferHeight)
                    };
                    swapchainTarget.colorAttachments = { backbufferColor };
                    swapchainTarget.hasDepthAttachment = true;
                    swapchainTarget.depthAttachment = backbufferDepth;

                    postProcess.RenderToTarget(resolvedHdrTexture, swapchainTarget);
                }

                cmd.End();
                device.Submit(cmd);

                // Editor (ImGui renders on top of default backbuffer)
                {
                    A3_PROFILE_PASS(profiler, "Editor UI");
                    ImGui::SetNextWindowSize(ImVec2(520.0f, 720.0f), ImGuiCond_FirstUseEver);
                    if (ImGui::Begin("Editor")) {
                        editor.BeginPerformance(profiler);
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

            scene.Unload();
            profiler.Shutdown();
        }

        DefaultTextures::Shutdown();
    }

    rhi::ShutdownDevice();
    return exitCode;
}
