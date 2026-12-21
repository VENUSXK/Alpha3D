#pragma once

#include <string>

#include "core/Viewport.h"
#include "rhi/RHITypes.h"

class Camera;
class PostProcess;
class RenderProfiler;
class Scene;

class Capture {
public:
    int width = 1920;
    int height = 1080;
    bool showFrame = false;
    bool includeTAA = false;
    int taaFrames = 3;
    char outputDirectory[512] = "./captures/";
    char fileName[256] = "capture.png";

    Capture() = default;
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    void Request() { captureRequested = true; }
    bool HasPendingRequest() const { return captureRequested; }
    bool CaptureFrame(Scene& scene, Camera& camera, PostProcess& postProcess, RenderProfiler& profiler, int mainWidth, int mainHeight);
    const std::string& GetStatus() const { return status; }

private:
    bool EnsureTargets();
    bool SaveOutput();

    Viewport hdrViewport;
    bool hdrViewportInitialized = false;
    rhi::TextureHandle m_outputTexture{};
    int allocatedWidth = 0;
    int allocatedHeight = 0;
    bool captureRequested = false;
    std::string status;
};
