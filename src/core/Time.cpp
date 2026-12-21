#include "core/Time.h"
#include "glfw/glfw3.h"

// Time.cpp
float Time::delta_time = 0.0f;
double Time::last_time = 0.0f;
std::optional<float> Time::fixed_time = std::nullopt;

void Time::Update() {
    double current = glfwGetTime();
    delta_time = (float)(current - last_time);
    last_time = current;
}

float Time::Now() {
    if (fixed_time.has_value()) {
        return *fixed_time;
    }
    return static_cast<float>(glfwGetTime());
}