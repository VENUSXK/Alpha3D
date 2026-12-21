#include "utils/RegressionSuite.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include <stb_image.h>

#include "components/SkyAtmosphere.h"
#include "components/SunLight.h"
#include "core/Log.h"
#include "core/Time.h"
#include "renderer/Camera.h"
#include "renderer/Capture.h"
#include "renderer/GTAO.h"
#include "renderer/PostProcess.h"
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

} // namespace RegressionSuite
