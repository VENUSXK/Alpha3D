#pragma once

#include <string>

class Camera;
class PostProcess;
class RenderProfiler;
class Scene;

namespace RegressionSuite {

// Renders a deterministic 4-shot visual regression suite to outputDir.
// Returns true if all captures succeeded.
bool RunCaptureSuite(
    const std::string& outputDir,
    Scene& scene,
    Camera& camera,
    PostProcess& postProcess,
    RenderProfiler& profiler
);

// Compares every PNG in the regression suite between baselineDir and candidateDir.
// maxAllowedChannelDiff = 0 enforces bit-exact pixel parity.
// Returns 0 on pass, non-zero on mismatch or missing file.
int RunCompareSuite(
    const std::string& baselineDir,
    const std::string& candidateDir,
    int maxAllowedChannelDiff = 0
);

// Programmatically verifies RenderGraph Dead-Pass Culling, transient pool eviction,
// Debug Preview pass injection, and dumps compiled DAG + Sync2 barriers to log.
bool RunRenderGraphVerification(
    Scene& scene,
    Camera& camera,
    PostProcess& postProcess,
    RenderProfiler& profiler
);

} // namespace RegressionSuite
