#pragma once
#include <optional>

// Time.h
class Time {
public:
    static void Update();
    static float DeltaTime() { return delta_time; }
    static float Now();
    static void SetFixedTime(std::optional<float> fixedSeconds) { fixed_time = fixedSeconds; }
private:
    static float delta_time;
    static double last_time;
    static std::optional<float> fixed_time;
};