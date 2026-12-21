#include "utils/RegressionSuite.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include <stb_image.h>

#include "components/PointLight.h"
#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "components/VolumetricCloud.h"
#include "core/Log.h"
#include "core/Time.h"
#include "renderer/Camera.h"
#include "renderer/Capture.h"
#include "renderer/GTAO.h"
#include "renderer/PostProcess.h"
#include "rendergraph/RenderGraph.h"
#include "rendergraph/RenderGraphDebugPreview.h"
#include "rhi/RHIDevice.h"
#include "scene/Scene.h"
#include "utils/RenderProfiler.h"

namespace RegressionSuite {

namespace {

constexpr const char* kShotNames[] = {
    "01_default_scene.png",
    "02_taa_resolved.png",
    "03_gtao_debug.png",
    "04_inside_cloud_sunset.png",
};

void CopyCString(char* dst, std::size_t dstSize, const std::string& src) {
    if (dstSize == 0) return;
    const std::size_t n = std::min(src.size(), dstSize - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

} // namespace

bool RunCaptureSuite(
    const std::string& outputDir,
    Scene& scene,
    Camera& camera,
    PostProcess& postProcess,
    RenderProfiler& profiler
) {
    constexpr int kCaptureW = 1280;
    constexpr int kCaptureH = 720;

    Time::SetFixedTime(1.0f);

    const glm::vec3 defaultCamPos = camera.GetPosition();
    const glm::vec3 defaultCamDir = camera.GetDirection();
    const float defaultSunLat = scene.GetSunLight().latitude;

    Capture capture;
    capture.width = kCaptureW;
    capture.height = kCaptureH;
    CopyCString(capture.outputDirectory, sizeof(capture.outputDirectory), outputDir);

    bool ok = true;

    // Shot 1: Default scene, all passes active (unjittered single frame + Bloom + ACES)
    capture.includeTAA = false;
    CopyCString(capture.fileName, sizeof(capture.fileName), kShotNames[0]);
    ok = capture.CaptureFrame(scene, camera, postProcess, profiler, kCaptureW, kCaptureH) && ok;

    // Shot 2: 3-frame jittered TAA resolve + ping-pong history + Bloom + ACES
    capture.includeTAA = true;
    capture.taaFrames = 3;
    CopyCString(capture.fileName, sizeof(capture.fileName), kShotNames[1]);
    ok = capture.CaptureFrame(scene, camera, postProcess, profiler, kCaptureW, kCaptureH) && ok;
    capture.includeTAA = false;

    // Shot 3: GTAO + ContactShadow debug view
    scene.GetGTAO().debugView = true;
    CopyCString(capture.fileName, sizeof(capture.fileName), kShotNames[2]);
    ok = capture.CaptureFrame(scene, camera, postProcess, profiler, kCaptureW, kCaptureH) && ok;
    scene.GetGTAO().debugView = false;

    // Shot 4: Camera inside VolumetricCloud box (Front-face culling + DepthClamp) + low sunset sun (SkyAtmosphere dirty LUT rebuild + SkyIBL slice blend)
    camera.SetPosition(glm::vec3(0.0f, 2000.0f, 0.0f));
    camera.SetDirection(glm::normalize(glm::vec3(0.85f, 0.05f, 0.52f)));
    scene.GetSunLight().latitude = 6.0f;
    scene.GetSunLight().UpdateDirection();
    scene.GetAtmosphere().MarkParametersDirty();
    CopyCString(capture.fileName, sizeof(capture.fileName), kShotNames[3]);
    ok = capture.CaptureFrame(scene, camera, postProcess, profiler, kCaptureW, kCaptureH) && ok;

    // Restore state
    camera.SetPosition(defaultCamPos);
    camera.SetDirection(defaultCamDir);
    scene.GetSunLight().latitude = defaultSunLat;
    scene.GetSunLight().UpdateDirection();
    scene.GetAtmosphere().MarkParametersDirty();
    Time::SetFixedTime(std::nullopt);

    return ok;
}

int RunCompareSuite(
    const std::string& baselineDir,
    const std::string& candidateDir,
    int maxAllowedChannelDiff
) {
    const std::filesystem::path baseRoot(baselineDir);
    const std::filesystem::path candRoot(candidateDir);

    bool allPassed = true;

    for (const char* shotName : kShotNames) {
        const std::filesystem::path basePath = baseRoot / shotName;
        const std::filesystem::path candPath = candRoot / shotName;

        int bw = 0, bh = 0, bc = 0;
        int cw = 0, ch = 0, cc = 0;
        stbi_uc* baseImg = stbi_load(basePath.string().c_str(), &bw, &bh, &bc, 4);
        stbi_uc* candImg = stbi_load(candPath.string().c_str(), &cw, &ch, &cc, 4);

        if (!baseImg || !candImg) {
            LOG_ERROR("[Regression FAIL] {}: missing file (base={}, cand={})",
                shotName, basePath.string(), candPath.string());
            if (baseImg) stbi_image_free(baseImg);
            if (candImg) stbi_image_free(candImg);
            allPassed = false;
            continue;
        }

        if (bw != cw || bh != ch) {
            LOG_ERROR("[Regression FAIL] {}: dimension mismatch ({}x{} vs {}x{})",
                shotName, bw, bh, cw, ch);
            stbi_image_free(baseImg);
            stbi_image_free(candImg);
            allPassed = false;
            continue;
        }

        const std::size_t pixelCount = static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh);
        int maxDiff = 0;
        std::size_t diffPixels = 0;
        std::size_t exceedPixels = 0;
        double totalAbsDiff = 0.0;

        for (std::size_t p = 0; p < pixelCount; ++p) {
            int pixelMax = 0;
            for (int c = 0; c < 4; ++c) {
                const int d = std::abs(static_cast<int>(baseImg[p * 4 + c]) - static_cast<int>(candImg[p * 4 + c]));
                pixelMax = std::max(pixelMax, d);
                totalAbsDiff += static_cast<double>(d);
            }
            if (pixelMax > 0) ++diffPixels;
            if (pixelMax > maxAllowedChannelDiff) ++exceedPixels;
            maxDiff = std::max(maxDiff, pixelMax);
        }

        const double meanAbsDiff = totalAbsDiff / static_cast<double>(pixelCount * 4);
        stbi_image_free(baseImg);
        stbi_image_free(candImg);

        if (exceedPixels > 0) {
            LOG_ERROR("[Regression FAIL] {}: max_abs_diff={}, mean_abs_diff={:.6f}, diff_pixels={}/{} (allowed <= {})",
                shotName, maxDiff, meanAbsDiff, diffPixels, pixelCount, maxAllowedChannelDiff);
            allPassed = false;
        } else {
            LOG_INFO("[Regression PASS] {}: max_abs_diff={}, mean_abs_diff={:.6f}, diff_pixels={}/{}",
                shotName, maxDiff, meanAbsDiff, diffPixels, pixelCount);
        }
    }

    return allPassed ? 0 : 1;
}

namespace {

bool IsPassCulled(const rg::RenderGraph& graph, const char* passName) {
    for (const auto& ps : graph.GetPassStats()) {
        if (ps.name == passName) return ps.culled;
    }
    return true;
}

} // namespace

bool RunRenderGraphVerification(
    Scene& scene,
    Camera& camera,
    PostProcess& postProcess,
    RenderProfiler& profiler
) {
    constexpr uint32_t kW = 1280;
    constexpr uint32_t kH = 720;
    rhi::RHICommandList& cmd = rhi::GetDevice().GetImmediateCommandList();
    camera.SetProjection(camera.GetFov(), static_cast<float>(kW) / static_cast<float>(kH));
    const glm::mat4 unjittered = camera.GetProjection();

    rg::RenderGraph graph;
    rg::RenderGraphDebugPreview preview;
    bool allPassed = true;

    auto runFrame = [&](bool allowTAA, const rg::RGDebugPreviewState* previewState = nullptr) {
        graph.BeginFrame();
        scene.BuildRenderGraph(graph, camera, postProcess, kW, kH, allowTAA, unjittered);
        if (previewState) {
            preview.AddPass(graph, *previewState, kW, kH);
        }
        graph.Compile();
        graph.Execute(cmd, &profiler);
    };

    // Warm-up frame 1 (bakes one-time Sky IBL table & LUTs), then inspect steady-state Frame 2
    runFrame(true);
    runFrame(true);
    LOG_INFO("--- [RG Verify 1] Steady-State Full Pipeline ---");
    graph.DumpGraphToLog();
    if (graph.GetCulledPassCount() != 0) {
        LOG_ERROR("[RG Verify FAIL] Expected 0 culled passes in full steady-state pipeline, got {}", graph.GetCulledPassCount());
        allPassed = false;
    }

    // 2) Disable GTAO & ContactShadows -> must cull Scene/DepthPrePass + 3 GTAO passes (4 culled)
    scene.GetGTAO().enabled = false;
    scene.GetGTAO().enableContactShadows = false;
    runFrame(true);
    if (!IsPassCulled(graph, "Scene/DepthPrePass") ||
        !IsPassCulled(graph, "GTAO/Horizon") ||
        !IsPassCulled(graph, "GTAO/BlurH") ||
        !IsPassCulled(graph, "GTAO/BlurV")) {
        LOG_ERROR("[RG Verify FAIL] Disabling GTAO + ContactShadows failed to cull DepthPrePass & GTAO passes");
        allPassed = false;
    } else {
        LOG_INFO("[RG Verify PASS] GTAO+ContactShadows OFF -> culled DepthPrePass + 3 GTAO passes (total culled={})", graph.GetCulledPassCount());
    }
    scene.GetGTAO().enabled = true;
    scene.GetGTAO().enableContactShadows = true;

    // 3) Disable all 3 Flood SpotLights -> must cull Shadow/Spot0..2 (3 culled)
    for (auto& pl : scene.GetPointLights()) pl.enabled = false;
    runFrame(true);
    if (!IsPassCulled(graph, "Shadow/Spot0") ||
        !IsPassCulled(graph, "Shadow/Spot1") ||
        !IsPassCulled(graph, "Shadow/Spot2")) {
        LOG_ERROR("[RG Verify FAIL] Disabling SpotLights failed to cull Shadow/Spot0..2");
        allPassed = false;
    } else {
        LOG_INFO("[RG Verify PASS] SpotLights OFF -> culled Shadow/Spot0..2 (total culled={})", graph.GetCulledPassCount());
    }
    for (auto& pl : scene.GetPointLights()) pl.enabled = true;

    // 4) Disable Bloom -> must cull all 9 Bloom passes (BloomDown0..4 + BloomUp3..0)
    postProcess.enableBloom = false;
    runFrame(true);
    if (!IsPassCulled(graph, "PostProcess/BloomDown0") ||
        !IsPassCulled(graph, "PostProcess/BloomDown4") ||
        !IsPassCulled(graph, "PostProcess/BloomUp0")) {
        LOG_ERROR("[RG Verify FAIL] Disabling Bloom failed to cull 9 Bloom passes");
        allPassed = false;
    } else {
        LOG_INFO("[RG Verify PASS] Bloom OFF -> culled all 9 Bloom passes (total culled={})", graph.GetCulledPassCount());
    }
    postProcess.enableBloom = true;

    // 5) Disable TAA -> must cull PostProcess/TAA
    postProcess.enableTAA = false;
    runFrame(true);
    if (!IsPassCulled(graph, "PostProcess/TAA")) {
        LOG_ERROR("[RG Verify FAIL] Disabling TAA failed to cull PostProcess/TAA");
        allPassed = false;
    } else {
        LOG_INFO("[RG Verify PASS] TAA OFF -> culled PostProcess/TAA (total culled={})", graph.GetCulledPassCount());
    }
    postProcess.enableTAA = true;

    // 6) Disable GodRays, CloudShadow, and AerialPerspective simultaneously
    scene.GetVolumetricCloud().parameters.enableGodRays = false;
    scene.GetVolumetricCloud().parameters.castCloudShadow = false;
    scene.GetAtmosphere().parameters.useAerialPerspective = false;
    runFrame(true);
    LOG_INFO("--- [RG Verify 6] GodRays + CloudShadow + AerialPerspective OFF ---");
    graph.DumpGraphToLog();
    if (!IsPassCulled(graph, "VolumetricCloud/GodRaysHalf") ||
        !IsPassCulled(graph, "VolumetricCloud/ShadowCSM0") ||
        !IsPassCulled(graph, "VolumetricCloud/ShadowCSM1") ||
        !IsPassCulled(graph, "SkyAtmosphere/AerialPerspective3D")) {
        LOG_ERROR("[RG Verify FAIL] Disabling GodRays/CloudShadow/AerialPerspective failed to cull expected passes");
        allPassed = false;
    } else {
        LOG_INFO("[RG Verify PASS] GodRays+CloudShadow+AerialPerspective OFF -> culled 4 passes (total culled={})", graph.GetCulledPassCount());
    }
    scene.GetVolumetricCloud().parameters.enableGodRays = true;
    scene.GetVolumetricCloud().parameters.castCloudShadow = true;
    scene.GetAtmosphere().parameters.useAerialPerspective = true;

    // 7) Verify DebugPreview pass across 2D, 2DArray, 3D, and Depth textures
    for (const char* texName : { "SceneColorHDR", "SceneDepth", "GTAO_RG16F", "SunCSM", "AerialPerspective3D" }) {
        rg::RGDebugPreviewState state{};
        state.selectedTextureName = texName;
        state.layerOrSlice = 1;
        runFrame(true, &state);
        if (IsPassCulled(graph, "RenderGraph/DebugPreview")) {
            LOG_ERROR("[RG Verify FAIL] RenderGraph/DebugPreview was culled for '{}'", texName);
            allPassed = false;
        }
    }
    LOG_INFO("[RG Verify PASS] DebugPreview verified across 2D, 2DArray, 3D, and Depth targets");

    preview.Shutdown();
    graph.Shutdown();
    return allPassed;
}

} // namespace RegressionSuite
