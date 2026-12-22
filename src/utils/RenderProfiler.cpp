#include "utils/RenderProfiler.h"

#include <algorithm>
#include <limits>

#include "rhi/RHICommandList.h"
#include "rhi/RHIDevice.h"

namespace {
constexpr std::size_t HistorySize = 120;
}

void RenderProfiler::BeginFrame() {
    const Clock::time_point now = Clock::now();
    if (hasPrevFrameStart) {
        wallFrameMs = std::chrono::duration<double, std::milli>(now - prevFrameStart).count();
        if (wallFrameMs > 0.0 && wallFrameMs < 5000.0) {
            wallFrameHistory.push_back(static_cast<float>(wallFrameMs));
            if (wallFrameHistory.size() > 30) wallFrameHistory.pop_front();
        }
    }
    prevFrameStart = now;
    hasPrevFrameStart = true;

    PollGpuQueries();
    if (!enabled || paused || !rhi::HasDevice()) return;

    for (auto& entry : records) entry.second.frameCpuMs = 0.0;
    frameStart = now;
    frameStartQuery = AcquireQuery();
    frameEndQuery = AcquireQuery();
    rhi::GetDevice().GetImmediateCommandList().WriteTimestamp(frameStartQuery);
    frameOpen = true;
}

void RenderProfiler::EndFrame() {
    if (!frameOpen) return;

    frameCpuMs = std::chrono::duration<double, std::milli>(Clock::now() - frameStart).count();
    if (!discardCurrentFrame)
        PushHistory(frameCpuHistory, static_cast<float>(frameCpuMs));
    for (auto& entry : records) {
        Record& record = entry.second;
        if (!discardCurrentFrame && record.frameCpuMs > 0.0) {
            record.latestCpuMs = record.frameCpuMs;
            record.cpuTotalMs += record.frameCpuMs;
            ++record.cpuSamples;
            PushHistory(record.cpuHistory, static_cast<float>(record.frameCpuMs));
        }
        record.frameCpuMs = 0.0;
    }

    if (rhi::HasDevice()) {
        rhi::GetDevice().GetImmediateCommandList().WriteTimestamp(frameEndQuery);
    }
    if (!discardCurrentFrame) GetOrCreateRecord("Top-level GPU").pendingQueries++;
    pendingQueries.push_back({ frameStartQuery, frameEndQuery, "Top-level GPU", discardCurrentFrame });
    frameStartQuery = {};
    frameEndQuery = {};
    frameOpen = false;
    discardCurrentFrame = false;
}

RenderProfiler::ScopeToken RenderProfiler::BeginPass(const char* name) {
    ScopeToken token;
    if (!enabled || paused || name == nullptr || *name == '\0' || !rhi::HasDevice()) return token;

    token.name = scopeStack.empty() ? name : scopeStack.back() + "/" + name;
    scopeStack.push_back(token.name);
    token.cpuStart = Clock::now();
    token.startQuery = AcquireQuery();
    token.endQuery = AcquireQuery();
    rhi::GetDevice().GetImmediateCommandList().WriteTimestamp(token.startQuery);
    token.active = true;
    GetOrCreateRecord(token.name).pendingQueries++;
    return token;
}

void RenderProfiler::EndPass(ScopeToken& token) {
    if (!token.active) return;

    if (rhi::HasDevice()) {
        rhi::GetDevice().GetImmediateCommandList().WriteTimestamp(token.endQuery);
    }
    const double cpuMs = std::chrono::duration<double, std::milli>(Clock::now() - token.cpuStart).count();
    Record& record = GetOrCreateRecord(token.name);
    record.frameCpuMs += cpuMs;
    if (!frameOpen) {
        record.latestCpuMs = cpuMs;
        record.cpuTotalMs += cpuMs;
        ++record.cpuSamples;
        PushHistory(record.cpuHistory, static_cast<float>(cpuMs));
        record.frameCpuMs = 0.0;
    }
    const bool discard = discardCurrentFrame && token.name.rfind("One-time/", 0) != 0;
    pendingQueries.push_back({ token.startQuery, token.endQuery, token.name, discard });

    if (!scopeStack.empty()) scopeStack.pop_back();
    token.active = false;
}

void RenderProfiler::SetEnabled(bool value) {
    if (enabled == value) return;
    enabled = value;
}

void RenderProfiler::SetPaused(bool value) {
    if (paused == value) return;
    paused = value;
}

rhi::QueryHandle RenderProfiler::AcquireQuery() {
    if (!freeQueries.empty()) {
        const rhi::QueryHandle query = freeQueries.back();
        freeQueries.pop_back();
        return query;
    }
    return rhi::GetDevice().CreateTimestampQuery();
}

void RenderProfiler::ReleaseQuery(rhi::QueryHandle query) {
    if (query.IsValid()) freeQueries.push_back(query);
}

void RenderProfiler::PollGpuQueries() {
    if (!rhi::HasDevice()) return;
    rhi::RHIDevice& device = rhi::GetDevice();

    for (auto it = pendingQueries.begin(); it != pendingQueries.end();) {
        uint64_t endNs = 0;
        if (!device.TryGetTimestampResult(it->end, endNs)) {
            ++it;
            continue;
        }
        uint64_t startNs = 0;
        device.TryGetTimestampResult(it->start, startNs);

        if (it->discard) {
            ReleaseQuery(it->start);
            ReleaseQuery(it->end);
            it = pendingQueries.erase(it);
            continue;
        }
        const double gpuMs = endNs >= startNs ? static_cast<double>(endNs - startNs) / 1000000.0 : 0.0;

        Record& record = GetOrCreateRecord(it->passName);
        record.latestGpuMs = gpuMs;
        if (it->passName == "Top-level GPU") frameGpuMs = gpuMs;
        record.gpuTotalMs += gpuMs;
        record.minGpuMs = record.gpuSamples == 0 ? gpuMs : std::min(record.minGpuMs, gpuMs);
        record.maxGpuMs = record.gpuSamples == 0 ? gpuMs : std::max(record.maxGpuMs, gpuMs);
        ++record.gpuSamples;
        if (record.pendingQueries > 0) --record.pendingQueries;
        PushHistory(record.gpuHistory, static_cast<float>(gpuMs));

        ReleaseQuery(it->start);
        ReleaseQuery(it->end);
        it = pendingQueries.erase(it);
    }
}

RenderProfiler::Record& RenderProfiler::GetOrCreateRecord(const std::string& name) {
    auto result = records.emplace(name, Record{});
    if (result.second) result.first->second.name = name;
    return result.first->second;
}

void RenderProfiler::PushHistory(std::deque<float>& history, float value) {
    history.push_back(value);
    if (history.size() > HistorySize) history.pop_front();
}

std::vector<RenderProfiler::PassStats> RenderProfiler::GetStats() const {
    std::vector<PassStats> result;
    result.reserve(records.size());
    for (const auto& entry : records) {
        const Record& record = entry.second;
        PassStats stats;
        stats.name = record.name;
        stats.cpuMs = record.latestCpuMs;
        stats.gpuMs = record.latestGpuMs;
        stats.averageCpuMs = record.cpuSamples ? record.cpuTotalMs / record.cpuSamples : 0.0;
        stats.averageGpuMs = record.gpuSamples ? record.gpuTotalMs / record.gpuSamples : 0.0;
        stats.minGpuMs = record.minGpuMs;
        stats.maxGpuMs = record.maxGpuMs;
        stats.cpuSamples = record.cpuSamples;
        stats.gpuSamples = record.gpuSamples;
        stats.gpuPending = record.pendingQueries > 0;
        stats.cpuHistory.assign(record.cpuHistory.begin(), record.cpuHistory.end());
        stats.gpuHistory.assign(record.gpuHistory.begin(), record.gpuHistory.end());
        result.push_back(std::move(stats));
    }
    std::sort(result.begin(), result.end(), [](const PassStats& a, const PassStats& b) {
        return a.name < b.name;
    });
    return result;
}

double RenderProfiler::GetAverageFrameCpuMs() const {
    if (frameCpuHistory.empty()) return 0.0;
    double total = 0.0;
    for (float value : frameCpuHistory) total += value;
    return total / static_cast<double>(frameCpuHistory.size());
}

double RenderProfiler::GetAverageFrameGpuMs() const {
    const auto found = records.find("Top-level GPU");
    if (found == records.end() || found->second.gpuSamples == 0) return 0.0;
    return found->second.gpuTotalMs / static_cast<double>(found->second.gpuSamples);
}

double RenderProfiler::GetAverageWallFrameMs() const {
    if (wallFrameHistory.empty()) return wallFrameMs;
    double total = 0.0;
    for (float value : wallFrameHistory) total += value;
    return total / static_cast<double>(wallFrameHistory.size());
}

void RenderProfiler::Reset() {
    records.clear();
    for (PendingQuery& pending : pendingQueries) pending.discard = true;
    discardCurrentFrame = frameOpen;
    frameCpuMs = 0.0;
    frameGpuMs = 0.0;
    wallFrameHistory.clear();
    frameCpuHistory.clear();
}

void RenderProfiler::ResetFrameHistory() {
    for (auto it = records.begin(); it != records.end();) {
        if (it->first.rfind("One-time/", 0) == 0) ++it;
        else it = records.erase(it);
    }
    for (PendingQuery& pending : pendingQueries) {
        if (pending.passName.rfind("One-time/", 0) != 0)
            pending.discard = true;
    }
    discardCurrentFrame = frameOpen;
    frameCpuMs = 0.0;
    frameGpuMs = 0.0;
    wallFrameHistory.clear();
    frameCpuHistory.clear();
}

void RenderProfiler::Shutdown() {
    if (rhi::HasDevice()) {
        rhi::RHIDevice& device = rhi::GetDevice();
        for (rhi::QueryHandle q : freeQueries) device.DestroyTimestampQuery(q);
        for (const PendingQuery& pending : pendingQueries) {
            device.DestroyTimestampQuery(pending.start);
            device.DestroyTimestampQuery(pending.end);
        }
        if (frameStartQuery) device.DestroyTimestampQuery(frameStartQuery);
        if (frameEndQuery) device.DestroyTimestampQuery(frameEndQuery);
    }
    freeQueries.clear();
    pendingQueries.clear();
    scopeStack.clear();
    records.clear();
    frameStartQuery = {};
    frameEndQuery = {};
    frameCpuHistory.clear();
    frameOpen = false;
}

RenderProfileScope::RenderProfileScope(RenderProfiler& profiler, const char* name)
    : profiler(profiler), token(profiler.BeginPass(name)) {
}

RenderProfileScope::~RenderProfileScope() {
    profiler.EndPass(token);
}
