#include "core/Editor.h"


#include <algorithm>
#include <cmath>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_vulkan.h>
#include <imgui_internal.h>

#include "core/Log.h"
#include "core/Window.h"
#include "rhi/RHIDevice.h"
#include "../rhi/vulkan/VKCommandList.h"
#include "../rhi/vulkan/VKDevice.h"

#include "renderer/GTAO.h"
#include "renderer/Camera.h"
#include "components/PointLight.h"
#include "components/SunLight.h"
#include "utils/RenderProfiler.h"

#include "scene/GameObject.h"
#include "scene/Scene.h"

#include "components/SkyAtmosphere.h"
#include "components/VolumetricCloud.h"

#include "utils/Transform.h"

#include <glm/gtc/matrix_transform.hpp>

#include "components/Terrain.h"
#include "renderer/Capture.h"
#include "renderer/PostProcess.h"
#include "rendergraph/RenderGraph.h"
#include "rendergraph/RenderGraphDebugPreview.h"

void Editor::Init(Window* window)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

	currentScale = window->GetCurrentScale();

	this->font_name = "assets/fonts/Inter-Medium.ttf";
	this->font_small = io.Fonts->AddFontFromFileTTF(this->font_name.c_str(), 13.f * currentScale);

    ImGui::GetStyle().ScaleAllSizes(currentScale);
    LOG_INFO("editor created x{} scale", currentScale);

    m_isVulkan = (rhi::HasDevice() && rhi::GetDevice().GetBackendType() == rhi::BackendType::Vulkan);
    if (m_isVulkan) {
        rhi::vk::VKDevice* vkDev = rhi::vk::GetVKDevice();
        ImGui_ImplGlfw_InitForVulkan(window->GetGLFWWindow(), true);

        VkFormat colorFormat = vkDev->GetSwapchainFormat();
        VkPipelineRenderingCreateInfoKHR renderingInfo{};
        renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
        renderingInfo.colorAttachmentCount = 1;
        renderingInfo.pColorAttachmentFormats = &colorFormat;
        renderingInfo.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
        renderingInfo.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;

        ImGui_ImplVulkan_InitInfo initInfo{};
        initInfo.ApiVersion = VK_API_VERSION_1_4;
        initInfo.Instance = vkDev->GetInstance();
        initInfo.PhysicalDevice = vkDev->GetPhysicalDevice();
        initInfo.Device = vkDev->GetLogicalDevice();
        initInfo.QueueFamily = vkDev->GetGraphicsQueueFamily();
        initInfo.Queue = vkDev->GetGraphicsQueue();
        initInfo.DescriptorPoolSize = 16;
        initInfo.MinImageCount = std::max(2u, vkDev->GetSwapchainImageCount());
        initInfo.ImageCount = std::max(2u, vkDev->GetSwapchainImageCount());
        initInfo.UseDynamicRendering = true;
        initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        initInfo.PipelineInfoMain.PipelineRenderingCreateInfo = renderingInfo;

        ImGui_ImplVulkan_Init(&initInfo);
        vkDev->SetImGuiRenderCallback([](VkCommandBuffer vkCmd) {
            if (ImDrawData* drawData = ImGui::GetDrawData()) {
                ImGui_ImplVulkan_RenderDrawData(drawData, vkCmd);
            }
        });
    } else {
        ImGui_ImplGlfw_InitForOpenGL(window->GetGLFWWindow(), true);
        ImGui_ImplOpenGL3_Init();
    }
    m_initialized = true;
}

void Editor::Update(const Window& window)
{
	const float newScale = window.GetCurrentScale();
	if (newScale <= 0.0f || std::abs(newScale - currentScale) < 0.001f) {
		return;
	}

	const float scaleRatio = newScale / currentScale;
	ImGui::GetStyle().ScaleAllSizes(scaleRatio);

	ImGuiIO& io = ImGui::GetIO();
	io.Fonts->Clear();
	this->font_small = io.Fonts->AddFontFromFileTTF(this->font_name.c_str(), 13.f * newScale);
	io.FontDefault = font_small;

	currentScale = newScale;
	LOG_INFO("Editor UI scale changed to {}", currentScale);
}

Editor::~Editor()
{
    if (!m_initialized) return;
    if (m_isVulkan) {
        if (rhi::vk::VKDevice* vkDev = rhi::vk::GetVKDevice()) {
            vkDev->WaitIdle();
            vkDev->SetImGuiRenderCallback({});
        }
        ImGui_ImplVulkan_Shutdown();
    } else {
        ImGui_ImplOpenGL3_Shutdown();
    }
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    m_initialized = false;
}



void Editor::HandleHotkeys(Window& window) {
    GLFWwindow* glfwWin = window.GetGLFWWindow();
    if (!glfwWin) return;
    const bool f1Down = (glfwGetKey(glfwWin, GLFW_KEY_F1) == GLFW_PRESS);
    if (f1Down && !m_prevF1Down) {
        m_uiVisible = !m_uiVisible;
    }
    m_prevF1Down = f1Down;
}

void Editor::DrawStatusOverlay(const char* backendLabel, int width, int height, const RenderProfiler& profiler) {
    const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
    if (displaySize.x <= 0.0f || displaySize.y <= 0.0f) return;

    const double avgMs = profiler.GetAverageWallFrameMs();
    const double fps = avgMs > 0.0 ? (1000.0 / avgMs) : 0.0;

    const float pad = 12.0f * currentScale;
    ImGui::SetNextWindowPos(ImVec2(displaySize.x - pad, pad), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.98f, 0.82f, 0.16f, 0.94f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.72f, 0.56f, 0.04f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.06f, 0.06f, 0.06f, 1.0f));

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoMove;

    if (ImGui::Begin("##StatusOverlay", nullptr, flags)) {
        ImGui::Text("%s | %dx%d | %.0f FPS | %.1f ms",
            backendLabel ? backendLabel : "RHI",
            width,
            height,
            fps,
            avgMs);
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
}

void Editor::BeginFrame() {
    if (m_isVulkan) {
        ImGui_ImplVulkan_NewFrame();
    } else {
        ImGui_ImplOpenGL3_NewFrame();
    }
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}
void Editor::BeginTerrain(Terrain& terrain) {
	if (!ImGui::CollapsingHeader("Terrain")) return;
}


void Editor::DrawCameraContent(Camera& camera) {
	ImGui::PushID("Camera");
	ImGui::SeparatorText("View");
	auto fovToMm = [](float fov_deg, float sensor_diag = 43.27f) -> float {
		float fov_rad = glm::radians(fov_deg);
		return (sensor_diag / 2.0f) / std::tan(fov_rad / 2.0f);
	};
	auto mmToFov = [](float mm, float sensor_diag = 43.27f) -> float {
		return glm::degrees(2.0f * std::atan((sensor_diag / 2.0f) / mm));
	};
	float fov = camera.GetFov();
	float mm = fovToMm(fov);
	if (ImGui::SliderFloat("Focal Length", &mm, fovToMm(170.0f), fovToMm(10.0f), "%.1f mm")) {
		mm = glm::clamp(mm, 1.0f, 500.0f); // 防止极端值
		camera.SetFov(mmToFov(mm));
	}
	ImGui::SeparatorText("Movement");
	glm::vec3 position = camera.GetPosition();
	if (ImGui::InputFloat3("Position", &position.x, "%.2f")) {
		camera.SetPosition(position);
	}
	glm::vec3 direction = camera.GetDirection();
	if (ImGui::InputFloat3("Direction", &direction.x, "%.3f")) {
		camera.SetDirection(direction);
	}
	ImGui::InputFloat("Speed", &camera.moveSpeed, 0.5f, 1.0f, "%.1f");
	ImGui::PopID();
}

void Editor::BeginCamera(Camera & camera) {
	if (!ImGui::CollapsingHeader("Camera")) return;
	DrawCameraContent(camera);
}

void Editor::BeginGTAO(GTAO& gtao) {
	if (!ImGui::CollapsingHeader("GTAO")) return;
	ImGui::PushID("GTAO");
	ImGui::Checkbox("Enable GTAO", &gtao.enabled);
	ImGui::BeginDisabled(!gtao.enabled);
	ImGui::SliderFloat("Radius", &gtao.radius, 0.2f, 50.0f, "%.2f m");
	ImGui::SliderFloat("Strength", &gtao.strength, 0.0f, 10.0f, "%.2f");
	ImGui::Checkbox("Multi-Bounce", &gtao.multiBounce);
	ImGui::Checkbox("Debug View (AO Only)", &gtao.debugView);
	ImGui::EndDisabled();
	ImGui::SeparatorText("Screen-Space Contact Shadows");
	ImGui::Checkbox("Enable Contact Shadows", &gtao.enableContactShadows);
	ImGui::BeginDisabled(!gtao.enableContactShadows);
	ImGui::SliderFloat("Ray Length", &gtao.contactShadowLength, 0.05f, 10.0f, "%.2f m");
	ImGui::SliderFloat("Thickness", &gtao.contactShadowThickness, 0.01f, 3.0f, "%.2f m");
	ImGui::EndDisabled();
	ImGui::PopID();
}

void Editor::BeginPostProcess(PostProcess& postProcess) {
	if (!ImGui::CollapsingHeader("PostProcess")) return;
	ImGui::PushID("Post Process");
	ImGui::Combo("Tone Mapping", &postProcess.toneMappingMode, "Reinhard\0ACES Filmic\0");
	ImGui::SliderFloat("Exposure", &postProcess.exposure, -10.0f, 10.0f, "%.2f EV");
	ImGui::SliderFloat("Gamma", &postProcess.gamma, 1.0f, 3.0f, "%.2f");
	ImGui::SeparatorText("Temporal Anti-Aliasing (TAA)");
	if (ImGui::Checkbox("Enable TAA", &postProcess.enableTAA)) {
		postProcess.ResetTAAHistory();
	}
	ImGui::BeginDisabled(!postProcess.enableTAA);
	ImGui::SliderFloat("TAA Blend", &postProcess.taaBlend, 0.005f, 1.0f, "%.3f");
	ImGui::SliderFloat("TAA Variance Gamma", &postProcess.taaVarianceGamma, 0.10f, 5.0f, "%.2f");
	ImGui::EndDisabled();
	ImGui::SeparatorText("HDR Bloom");
	ImGui::Checkbox("Enable Bloom", &postProcess.enableBloom);
	ImGui::BeginDisabled(!postProcess.enableBloom);
	ImGui::SliderFloat("Bloom Threshold", &postProcess.bloomThreshold, 0.0f, 10.0f, "%.2f");
	ImGui::SliderFloat("Bloom Soft Knee", &postProcess.bloomSoftKnee, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("Bloom Intensity", &postProcess.bloomIntensity, 0.0f, 1.5f, "%.3f");
	ImGui::SliderFloat("Bloom Scatter", &postProcess.bloomScatter, 0.10f, 0.95f, "%.2f");
	ImGui::SliderFloat("Bloom Filter Radius", &postProcess.bloomFilterRadius, 0.001f, 0.025f, "%.4f");
	ImGui::SliderFloat("Bloom Max Brightness", &postProcess.bloomMaxBrightness, 2.0f, 128.0f, "%.1f");
	ImGui::EndDisabled();
	ImGui::PopID();
}

void Editor::DrawCaptureContent(Capture& capture) {
	ImGui::PushID("Capture");
	const int maxTextureSize = rhi::HasDevice()
		? static_cast<int>(rhi::GetDevice().GetCapabilities().maxTextureDimension2D)
		: 16384;
	ImGui::InputInt("Width", &capture.width); ImGui::InputInt("Height", &capture.height);
	capture.width = std::clamp(capture.width, 1, maxTextureSize); capture.height = std::clamp(capture.height, 1, maxTextureSize);
	ImGui::InputText("Output Directory", capture.outputDirectory, sizeof(capture.outputDirectory));
	ImGui::InputText("File Name", capture.fileName, sizeof(capture.fileName));
	ImGui::Checkbox("Show Frame", &capture.showFrame);
	if (ImGui::Button("Capture", ImVec2(-FLT_MIN, 0.0f))) capture.Request();
	if (!capture.GetStatus().empty()) ImGui::TextWrapped("%s", capture.GetStatus().c_str());
	ImGui::PopID();
}

void Editor::DrawCaptureGuideOverlay(const Capture& capture) {
	if (!capture.showFrame || capture.width <= 0 || capture.height <= 0) return;
	ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	if (displaySize.x <= 0.0f || displaySize.y <= 0.0f) return;
	float captureAspect = float(capture.width) / float(capture.height), displayAspect = displaySize.x / displaySize.y;
	ImVec2 frameSize = captureAspect < displayAspect ? ImVec2(displaySize.y * captureAspect, displaySize.y) : ImVec2(displaySize.x, displaySize.x / captureAspect);
	ImVec2 frameMin((displaySize.x - frameSize.x) * 0.5f, (displaySize.y - frameSize.y) * 0.5f), frameMax(frameMin.x + frameSize.x, frameMin.y + frameSize.y);
	ImDrawList* drawList = ImGui::GetBackgroundDrawList();
	ImU32 shadeColor = IM_COL32(0, 0, 0, 120), frameColor = IM_COL32(255, 210, 64, 255);
	drawList->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(displaySize.x, frameMin.y), shadeColor);
	drawList->AddRectFilled(ImVec2(0.0f, frameMax.y), displaySize, shadeColor);
	drawList->AddRectFilled(ImVec2(0.0f, frameMin.y), ImVec2(frameMin.x, frameMax.y), shadeColor);
	drawList->AddRectFilled(ImVec2(frameMax.x, frameMin.y), ImVec2(displaySize.x, frameMax.y), shadeColor);
	drawList->AddRect(frameMin, frameMax, frameColor, 0.0f, 0, 2.0f);
	drawList->AddLine(ImVec2(frameMin.x + frameSize.x / 3.0f, frameMin.y), ImVec2(frameMin.x + frameSize.x / 3.0f, frameMax.y), frameColor);
	drawList->AddLine(ImVec2(frameMin.x + frameSize.x * 2.0f / 3.0f, frameMin.y), ImVec2(frameMin.x + frameSize.x * 2.0f / 3.0f, frameMax.y), frameColor);
	drawList->AddLine(ImVec2(frameMin.x, frameMin.y + frameSize.y / 3.0f), ImVec2(frameMax.x, frameMin.y + frameSize.y / 3.0f), frameColor);
	drawList->AddLine(ImVec2(frameMin.x, frameMin.y + frameSize.y * 2.0f / 3.0f), ImVec2(frameMax.x, frameMin.y + frameSize.y * 2.0f / 3.0f), frameColor);
}

void Editor::BeginCapture(Capture& capture) {
	if (ImGui::CollapsingHeader("Capture")) {
		DrawCaptureContent(capture);
	}
	DrawCaptureGuideOverlay(capture);
}

void Editor::BeginDetails(GameObject& game_object) {
	Transform& transform = game_object.GetTransform();
	if (!ImGui::CollapsingHeader("Details")) return;
	ImGui::PushID("Details");
	ImGui::Text(game_object.GetName().c_str());
	ImGui::SeparatorText("Transform");
	ImGui::Text("Location:");
	glm::vec3 position = transform.position;
	bool positionChanged = false;
	positionChanged |= ImGui::DragFloat("X##trans_x", &position[0], 0.005f, -FLT_MAX, +FLT_MAX, "%.2f m");
	positionChanged |= ImGui::DragFloat("Y##trans_y", &position[1], 0.005f, -FLT_MAX, +FLT_MAX, "%.2f m");
	positionChanged |= ImGui::DragFloat("Z##trans_z", &position[2], 0.005f, -FLT_MAX, +FLT_MAX, "%.2f m");
	if (positionChanged)
		transform.SetPosition(position);
	ImGui::Separator();
	ImGui::Text("Rotation:");
	glm::vec3 rotation = transform.rotation;
	bool rotationChanged = false;
	rotationChanged |= ImGui::DragFloat("X##rotate_x", &rotation[0], 0.2f, -FLT_MAX, +FLT_MAX, "%.0f deg");
	rotationChanged |= ImGui::DragFloat("Y##rotate_y", &rotation[1], 0.2f, -FLT_MAX, +FLT_MAX, "%.0f deg");
	rotationChanged |= ImGui::DragFloat("Z##rotate_z", &rotation[2], 0.2f, -FLT_MAX, +FLT_MAX, "%.0f deg");
	if (rotationChanged)
		transform.SetRotation(rotation);
	ImGui::Separator();
	ImGui::Text("Scale:");
	glm::vec3 scale = transform.scale;
	if (ImGui::DragFloat3("Scale##scale", &scale.x, 0.05f, -FLT_MAX, +FLT_MAX, "%.3f"))
		transform.SetScale(scale);
	ImGui::SeparatorText("Inspector");
	if (game_object.light) {
		ImGui::Text("Light:");
		static float light_intensity_low = 0.0f, light_intensity_high = 20.0f;
		ImGui::ColorEdit3("Color##1", (float*)&(*game_object.light).color, ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Float);
		ImGui::SliderScalar("Intensity", ImGuiDataType_Float, &(*game_object.light).intensity, &light_intensity_low, &light_intensity_high, "%.1f lm");
	}
	if (game_object.pbr_custom_component) {
		ImGui::Text("PBR Parameters:");
		static float pbr_roughness_low = 0.01f, pbr_roughness_high = 1.0f;
		static float pbr_metallic_low = 0.0f, pbr_metallic_high = 1.0f;
		ImGui::ColorEdit3("Albedo##pbr_albedo", (float*)&(*game_object.pbr_custom_component).albedo, ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Float);
		ImGui::SliderScalar("Roughness", ImGuiDataType_Float, &(*game_object.pbr_custom_component).roughness, &pbr_roughness_low, &pbr_roughness_high, "%.2f");
		ImGui::SliderScalar("Metallic", ImGuiDataType_Float, &(*game_object.pbr_custom_component).metallic, &pbr_metallic_low, &pbr_metallic_high, "%.2f");
	}
	if (!game_object.light && !game_object.pbr_custom_component) {
		ImGui::Text("This object has no specific properties.");
	}
	ImGui::PopID();
}


void Editor::EndFrame() {
	ImGui::Render();
	if (m_isVulkan) {
		auto& vkCmd = static_cast<rhi::vk::VKCommandList&>(rhi::GetDevice().GetImmediateCommandList());
		vkCmd.DrawImGuiToSwapchain();
	} else {
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
	}
}

void Editor::DrawPerformanceContent(RenderProfiler& profiler) {
	ImGui::PushID("Performance");
	bool enabled = profiler.IsEnabled();
	if (ImGui::Checkbox("Profiling", &enabled)) profiler.SetEnabled(enabled);
	ImGui::SameLine();
	bool paused = profiler.IsPaused();
	if (ImGui::Checkbox("Pause", &paused)) profiler.SetPaused(paused);
	ImGui::SameLine();
	if (ImGui::Button("Reset")) profiler.Reset();
	ImGui::SameLine();
	const double averageFrameMs = profiler.GetAverageWallFrameMs();
	const double averageFps = averageFrameMs > 0.0 ? 1000.0 / averageFrameMs : 0.0;
	ImGui::Text("Frame Avg: %.2f ms  |  FPS Avg: %.1f", averageFrameMs, averageFps);
	auto stats = profiler.GetStats();
	std::stable_sort(stats.begin(), stats.end(), [](const auto& left, const auto& right) {
		if (left.averageGpuMs != right.averageGpuMs)
			return left.averageGpuMs > right.averageGpuMs;
		return left.averageCpuMs > right.averageCpuMs;
	});
	const double averageFrameGpuMs = profiler.GetAverageFrameGpuMs();
	const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV |
		ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
		ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
	ImGui::SeparatorText("Frame Regions");
	if (ImGui::BeginTable("Frame regions", 5, flags, ImVec2(0.0f, 260.0f))) {
		ImGui::TableSetupColumn("Region", ImGuiTableColumnFlags_WidthStretch, 2.5f);
		ImGui::TableSetupColumn("CPU", ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn("GPU", ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn("Avg GPU", ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn("GPU Avg Load", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableHeadersRow();
		for (const auto& region : stats) {
			if (region.name.rfind("One-time/", 0) == 0) continue;
			ImGui::PushID(region.name.c_str());
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(region.name.c_str());
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("GPU min %.3f ms, max %.3f ms\n%llu CPU / %llu GPU samples",
					region.minGpuMs, region.maxGpuMs,
					static_cast<unsigned long long>(region.cpuSamples),
					static_cast<unsigned long long>(region.gpuSamples));
			}
			ImGui::TableSetColumnIndex(1);
			if (region.name == "Top-level GPU") ImGui::TextUnformatted("-");
			else ImGui::Text("%.3f ms", region.cpuMs);
			ImGui::TableSetColumnIndex(2);
			if (region.gpuSamples == 0 && region.gpuPending) ImGui::TextUnformatted("pending");
			else ImGui::Text("%.3f ms", region.gpuMs);
			ImGui::TableSetColumnIndex(3);
			ImGui::Text("%.3f ms", region.averageGpuMs);
			ImGui::TableSetColumnIndex(4);
			const float fraction = averageFrameGpuMs > 0.0
				? static_cast<float>(std::min(region.averageGpuMs / averageFrameGpuMs, 1.0)) : 0.0f;
			char loadLabel[16];
			snprintf(loadLabel, sizeof(loadLabel), "%.1f%%", fraction * 100.0f);
			ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0.0f), loadLabel);
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
	bool hasOneTimeTasks = false;
	for (const auto& region : stats) {
		if (region.name.rfind("One-time/", 0) == 0) {
			hasOneTimeTasks = true;
			break;
		}
	}
	if (hasOneTimeTasks) {
		ImGui::SeparatorText("One-time Tasks");
		if (ImGui::BeginTable("One-time tasks", 4,
			ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
			ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
			ImGui::TableSetupColumn("Task", ImGuiTableColumnFlags_WidthStretch, 2.5f);
			ImGui::TableSetupColumn("CPU", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			ImGui::TableSetupColumn("GPU", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			ImGui::TableSetupColumn("Avg GPU", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			ImGui::TableHeadersRow();
			for (const auto& task : stats) {
				constexpr const char* prefix = "One-time/";
				if (task.name.rfind(prefix, 0) != 0) continue;
				ImGui::PushID(task.name.c_str());
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(task.name.c_str() + std::char_traits<char>::length(prefix));
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("GPU min %.3f ms, max %.3f ms\n%llu samples",
						task.minGpuMs, task.maxGpuMs,
						static_cast<unsigned long long>(task.gpuSamples));
				}
				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%.3f ms", task.cpuMs);
				ImGui::TableSetColumnIndex(2);
				if (task.gpuSamples == 0 && task.gpuPending) ImGui::TextUnformatted("pending");
				else ImGui::Text("%.3f ms", task.gpuMs);
				ImGui::TableSetColumnIndex(3);
				ImGui::Text("%.3f ms", task.averageGpuMs);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}
	ImGui::PopID();
}

void Editor::BeginPerformance(RenderProfiler& profiler) {
	if (!ImGui::CollapsingHeader("Performance")) return;
	DrawPerformanceContent(profiler);
}

bool Editor::HasPerformanceAffectingEdit() const
{
	const ImGuiContext* context = ImGui::GetCurrentContext();
	return context != nullptr &&
		(context->ActiveIdHasBeenEditedThisFrame ||
			(context->DeactivatedItemData.ElapseFrame == context->FrameCount &&
			 context->DeactivatedItemData.HasBeenEditedBefore));
}


bool Editor::Hover() const
{
    return ImGui::GetIO().WantCaptureMouse;
}

bool Editor::WantCaptureKeyboard() const
{
    return ImGui::GetIO().WantCaptureKeyboard;
}


bool Editor::BeginSunLight(SunLight& sunLight) {
	bool parametersChanged = false;
	bool directionChanged = false;
	bool orbitChanged = false;
	if (!ImGui::CollapsingHeader("Sun")) return false;
	ImGui::PushID("Sun Light");
	ImGui::SeparatorText("Day / Night Cycle");
	ImGui::Checkbox("Auto Day/Night Cycle", &sunLight.autoCycle);
	ImGui::SliderFloat("Cycle Speed", &sunLight.cycleSpeedDegPerSec, -30.0f, 30.0f, "%.2f deg/s");
	orbitChanged |= ImGui::SliderFloat("Orbit Angle", &sunLight.orbitAngle, 0.0f, 360.0f, "%.1f deg");
	orbitChanged |= ImGui::DragFloat("Orbit Azimuth", &sunLight.orbitAzimuth, 0.5f, -180.0f, 180.0f, "%.1f deg");

	ImGui::SeparatorText("Sun");
	directionChanged |= ImGui::DragFloat("Longitude", &sunLight.longitude, 0.5f, -180.0f, 180.0f, "%.1f deg");
	directionChanged |= ImGui::DragFloat("Latitude", &sunLight.latitude, 0.5f, -90.0f, 90.0f, "%.1f deg");
	sunLight.latitude = glm::clamp(sunLight.latitude, -90.0f, 90.0f);
	if (ImGui::ColorEdit3("Base Color", &sunLight.baseColor.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)) {
		sunLight.MarkColorDirty();
		parametersChanged = true;
	}
	parametersChanged |= ImGui::SliderFloat("Intensity", &sunLight.intensity, 0.0f, 100.0f, "%.1f");
	ImGui::SliderFloat("Disk Radius", &sunLight.diskAngularRadiusDeg, 0.25f, 3.0f, "%.2f deg");
	ImGui::SliderFloat("Disk HDR Intensity", &sunLight.diskIntensity, 0.0f, 200.0f, "%.1f");
	ImGui::SliderFloat("Halo Intensity", &sunLight.haloIntensity, 0.0f, 2.0f, "%.2f");

	ImGui::SeparatorText("Moon");
	parametersChanged |= ImGui::SliderFloat("Moon Intensity", &sunLight.moonIntensity, 0.0f, 5.0f, "%.2f");

	if (orbitChanged) {
		sunLight.ApplyOrbitAngle();
		parametersChanged = true;
	} else if (directionChanged) {
		sunLight.UpdateDirection();
		parametersChanged = true;
	}

	ImGui::SeparatorText("Shadows (CSM + PCSS)");
	ImGui::Checkbox("Use PCSS", &sunLight.usePCSS);
	ImGui::SliderFloat("Shadow Softness", &sunLight.shadowLightSize, 0.005f, 0.15f, "%.3f");
	ImGui::PopID();
	return parametersChanged;
}

void Editor::BeginPointLights(std::vector<PointLight>& pointLights, int& penumbraLight) {
	if (pointLights.empty()) return;
	if (!ImGui::CollapsingHeader("Lights")) return;
	ImGui::PushID("Point Lights");
	ImGui::RadioButton("Normal lighting", &penumbraLight, -1);
	ImGui::TextDisabled("Penumbra in meters: red = width, green = height (1.0 = 5 m)");
	for (size_t i = 0; i < pointLights.size(); ++i) {
		PointLight& light = pointLights[i];
		ImGui::PushID(static_cast<int>(i));
		ImGui::SeparatorText(light.name.c_str());
		ImGui::RadioButton("Show PCSS penumbra", &penumbraLight, static_cast<int>(i));
		ImGui::Checkbox("Enabled", &light.enabled);
		ImGui::DragFloat("Width", &light.width, 0.1f, 0.2f, 30.0f, "%.2f m");
		ImGui::DragFloat("Height", &light.height, 0.1f, 0.2f, 30.0f, "%.2f m");
		ImGui::SliderFloat("Barn Angle X", &light.barnAngleX, 5.0f, 85.0f, "%.1f deg");
		ImGui::SliderFloat("Barn Angle Y", &light.barnAngleY, 5.0f, 85.0f, "%.1f deg");
		ImGui::SliderFloat("Barn Softness", &light.barnSoftness, 0.02f, 0.9f, "%.2f");
		ImGui::ColorEdit3("Color", &light.color.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::DragFloat("Intensity", &light.intensity, 2.0f, 0.0f, 2000.0f, "%.1f");
		ImGui::DragFloat("Range", &light.range, 5.0f, 1.0f, 2000.0f, "%.0f m");
		ImGui::SliderFloat("Beam Strength", &light.beamStrength, 0.0f, 5.0f, "%.2fx");
		ImGui::PopID();
	}
	ImGui::PopID();
}

bool Editor::BeginSkyAtmosphere(SkyAtmosphere& sky) {
	SkyAtmosphereParams& p = sky.parameters;
	bool parametersChanged = false;
	if (!ImGui::CollapsingHeader("Atmosphere")) return false;
	ImGui::PushID("Sky Atmosphere");
	ImGui::SeparatorText("Planet");
	parametersChanged |= ImGui::DragFloat("Camera Height", &p.cameraHeight, 100.0f, 1.0f, 1000000.0f, "%.0f m");
	parametersChanged |= ImGui::DragFloat("Planet Radius", &p.planetRadius, 1000.0f, 1.0f, FLT_MAX, "%.0f m");
	parametersChanged |= ImGui::DragFloat("Atmosphere Radius", &p.atmosphereRadius, 1000.0f, p.planetRadius + 1.0f, FLT_MAX, "%.0f m");
	p.atmosphereRadius = glm::max(p.atmosphereRadius, p.planetRadius + 1.0f);
	ImGui::SeparatorText("Scattering");
	parametersChanged |= ImGui::Checkbox("Use Rayleigh Scattering", &p.useRayleigh);
	parametersChanged |= ImGui::Checkbox("Use Mie Scattering", &p.useMie);
	parametersChanged |= ImGui::Checkbox("Use Absorption", &p.useAbsorption);
	ImGui::SeparatorText("Ray Marching");
	parametersChanged |= ImGui::SliderInt("Primary Steps", &p.primarySteps, 1, 1024);
	parametersChanged |= ImGui::SliderInt("Light Steps", &p.lightSteps, 1, 128);
	ImGui::SeparatorText("Acceleration");
	parametersChanged |= ImGui::Checkbox("Use Transmittance LUT", &p.useTransmittanceLUT);
	parametersChanged |= ImGui::SliderInt("Transmittance LUT Steps", &p.transmittanceLUTSteps, 8, 256);
	parametersChanged |= ImGui::Checkbox("Use Sky-View LUT", &p.useSkyViewLUT);
	ImGui::SeparatorText("Aerial Perspective");
	parametersChanged |= ImGui::Checkbox("Use Aerial Perspective", &p.useAerialPerspective);
	float mieCoefficient = p.mieBeta.x * 1000000.0f;
	if (ImGui::SliderFloat("Mie Coefficient", &mieCoefficient, 0.0f, 200.0f, "%.1f")) {
		p.mieBeta = glm::vec3(mieCoefficient * 0.000001f);
		parametersChanged = true;
	}
	parametersChanged |= ImGui::SliderFloat("Mie Height", &p.mieHeight, 100.0f, 5000.0f, "%.0f m");
	parametersChanged |= ImGui::SliderFloat("Mie G", &p.mieG, 0.0f, 0.95f, "%.2f");
	parametersChanged |= ImGui::DragFloat("Max Distance", &p.aerialPerspectiveMaxDistance, 100.0f, 1000.0f, 100000.0f, "%.0f m");
	ImGui::SliderFloat("Object Distance Scale", &p.objectAerialPerspectiveDistanceScale, 0.1f, 10.0f, "%.2fx");
	if (parametersChanged) sky.MarkParametersDirty();
	ImGui::PopID();
	return parametersChanged;
}

bool Editor::BeginVolumetricCloud(VolumetricCloud& cloud) {
	VolumetricCloudParameters& p = cloud.parameters;
	bool parametersChanged = false;
	if (!ImGui::CollapsingHeader("Clouds")) return false;
	ImGui::PushID("Volumetric Cloud");
	ImGui::SeparatorText("Density");
	parametersChanged |= ImGui::DragFloat("Density Scale", &p.densityScale, 0.005f, 0.0f, 2.0f, "%.3f");
	parametersChanged |= ImGui::DragFloat("Extinction", &p.extinction, 0.005f, 0.0f, 2.0f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("Cloud Opacity", &p.cloudOpacity, 0.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("Cloud Map");
	parametersChanged |= ImGui::DragFloat("Cloud Map Scale", &p.cloudMapScale, 100.0f, 100.0f, 1000000.0f, "%.0f m");
	parametersChanged |= ImGui::SliderFloat("Coverage Blend", &p.cloudCoverageBlend, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::Checkbox("Animate Coverage Blend", &p.animateCoverageBlend);
	parametersChanged |= ImGui::SliderFloat("Coverage Variation", &p.coverageBlendAmplitude, 0.0f, 0.5f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Coverage Speed", &p.coverageBlendSpeed, 0.001f, 10.0f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("Anvil Bias", &p.anvilBias, -1.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("Height Shaping");
	parametersChanged |= ImGui::Checkbox("Use Height Profile", &p.useHeightProfile);
	parametersChanged |= ImGui::Checkbox("Use Base Reduction", &p.useBaseReduction);
	bool heightProfileChanged = false;
	heightProfileChanged |= ImGui::DragFloat4("Stratus Profile", &p.stratusProfile.x, 0.01f, 0.0f, 1.0f, "%.2f");
	heightProfileChanged |= ImGui::DragFloat4("Stratocumulus Profile", &p.stratocumulusProfile.x, 0.01f, 0.0f, 1.0f, "%.2f");
	heightProfileChanged |= ImGui::DragFloat4("Cumulus Profile", &p.cumulusProfile.x, 0.01f, 0.0f, 1.0f, "%.2f");
	if (heightProfileChanged) {
		auto constrainProfile = [](glm::vec4& profile) {
			profile.x = glm::clamp(profile.x, 0.0f, 0.997f); profile.y = glm::clamp(profile.y, profile.x + 0.001f, 0.998f);
			profile.z = glm::clamp(profile.z, profile.y, 0.999f); profile.w = glm::clamp(profile.w, profile.z + 0.001f, 1.0f);
		};
		constrainProfile(p.stratusProfile); constrainProfile(p.stratocumulusProfile);
		constrainProfile(p.cumulusProfile);
		parametersChanged = true;
	}
	ImGui::SeparatorText("Noise");
	parametersChanged |= ImGui::Checkbox("Use Low Frequency Noise", &p.useLowFreqNoise);
	parametersChanged |= ImGui::DragFloat("Low Frequency Noise Scale", &p.lowFreqNoiseScale, 10.0f, 10.0f, 100000.0f, "%.0f m");
	parametersChanged |= ImGui::Checkbox("Use High Frequency Noise", &p.useHighFreqNoise);
	parametersChanged |= ImGui::DragFloat("High Frequency Noise Scale", &p.highFreqNoiseScale, 5.0f, 1.0f, 10000.0f, "%.0f m");
	parametersChanged |= ImGui::SliderFloat("Erosion Strength", &p.erosionStrength, 0.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("Wind Animation");
	parametersChanged |= ImGui::DragFloat3("Wind Direction", &p.windDirection.x, 0.01f, -1.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::DragFloat("Wind Speed", &p.windSpeed, 1.0f, 0.0f, 500.0f, "%.1f m/s");
	parametersChanged |= ImGui::DragFloat("Noise Speed", &p.noiseSpeed, 1.0f, 0.0f, 1000.0f, "%.1f m/s");
	parametersChanged |= ImGui::DragFloat("Cloud Top Offset", &p.cloudTopOffset, 10.0f, -10000.0f, 10000.0f, "%.0f m");
	ImGui::SeparatorText("Lighting");
	parametersChanged |= ImGui::SliderFloat("Sun Light Multiplier", &p.sunLightMultiplier, 0.0f, 10.0f, "%.2fx");
	parametersChanged |= ImGui::Checkbox("Cast Cloud Shadow", &p.castCloudShadow);
	parametersChanged |= ImGui::SliderFloat("Cloud Shadow Strength", &p.cloudShadowStrength, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Ground Shadow Scale", &p.cloudGroundShadowScale, 0.0f, 2.0f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("Ground Shadow Threshold", &p.cloudGroundShadowThreshold, 0.0f, 0.8f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("Ground Shadow Min Light", &p.cloudGroundShadowMin, 0.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("Volumetric God Rays");
	parametersChanged |= ImGui::Checkbox("Enable God Rays", &p.enableGodRays);
	float densityScaled = p.godRayDensity * 10000.0f;
	if (ImGui::SliderFloat("God Ray Density", &densityScaled, 0.0f, 10.0f, "%.2f")) {
		p.godRayDensity = densityScaled * 0.0001f;
		parametersChanged = true;
	}
	parametersChanged |= ImGui::SliderFloat("God Ray Anisotropy (g)", &p.godRayAnisotropy, 0.0f, 0.95f, "%.2f");
	parametersChanged |= ImGui::DragFloat("God Ray Max Distance", &p.godRayMaxDistance, 200.0f, 500.0f, 40000.0f, "%.0f m");
	parametersChanged |= ImGui::DragFloat("God Ray Height Falloff", &p.godRayHeightFalloff, 50.0f, 100.0f, 5000.0f, "%.0f m");
	ImGui::SeparatorText("Ray Marching");
	parametersChanged |= ImGui::SliderInt("Primary Steps", &p.primarySteps, 8, 256);
	parametersChanged |= ImGui::SliderInt("Light Steps", &p.lightSteps, 1, 6);
	parametersChanged |= ImGui::SliderFloat("Ray Jitter", &p.rayJitterStrength, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Transmittance Cutoff", &p.transmittanceCutoff, 0.0001f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic);
	ImGui::SeparatorText("Nubis Lighting");
	parametersChanged |= ImGui::SliderFloat("Phase G", &p.phaseG, -0.95f, 0.95f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Silver Intensity", &p.silverIntensity, 0.0f, 5.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Silver Spread", &p.silverSpread, 0.0f, 0.99f, "%.2f");
	ImGui::SeparatorText("Multiple Scattering");
	parametersChanged |= ImGui::SliderInt("Octaves (N)", &p.multiScatterOctaves, 1, 4);
	parametersChanged |= ImGui::SliderFloat("Extinction (b)", &p.multiScatterExtinction, 0.05f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Attenuation (a <= b)", &p.multiScatterAttenuation, 0.0f, p.multiScatterExtinction, "%.2f");
	p.multiScatterAttenuation = glm::min(p.multiScatterAttenuation, p.multiScatterExtinction);
	parametersChanged |= ImGui::SliderFloat("Eccentricity (c)", &p.multiScatterEccentricity, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("Top Density Exponent", &p.heightExponentTop, 0.1f, 3.0f, "%.2f");
	parametersChanged |= ImGui::Checkbox("Use Vertical Probability", &p.useVerticalProbability);
	parametersChanged |= ImGui::SliderFloat("Lighting Density LOD Scale", &p.lightingDensityLodScale, 0.5f, 2.0f, "%.1fx");
	ImGui::SeparatorText("Aerial Perspective");
	parametersChanged |= ImGui::SliderFloat("Distance Scale", &p.aerialPerspectiveDistanceScale, 0.1f, 10.0f, "%.2fx");
	ImGui::SeparatorText("Cloud Volume");
	glm::vec3 scale = p.cloudMapVolumeScale;
	glm::vec3 translation = p.cloudMapVolumeTranslation;
	bool transformChanged = false;
	transformChanged |= ImGui::DragFloat3("Volume Scale", &scale.x, 100.0f, 1.0f, 1000000.0f, "%.0f m");
	transformChanged |= ImGui::DragFloat3("Volume Translation", &translation.x, 10.0f, -1000000.0f, 1000000.0f, "%.0f m");
	if (transformChanged) {
		scale = glm::max(scale, glm::vec3(0.01f));
		cloud.updateVolumeTransform(scale, translation);
		parametersChanged = true;
		p.cloudMapVolumeScale = scale;
		p.cloudMapVolumeTranslation = translation;
	}
	if (parametersChanged)
		cloud.MarkParametersDirty();
	ImGui::PopID();
	return parametersChanged;
}

void Editor::BeginHierarchy(Scene& scene) {
	if (!ImGui::CollapsingHeader("Scene")) return;
	ImGui::PushID("Scene");
	GameObject* selected = scene.GetSelected();
	for (const auto& object : scene.GetGameObjects()) {
		ImGui::PushID(object->GetID());
		if (ImGui::Selectable(object->GetName().c_str(), object.get() == selected)) scene.SetSelected(object->GetID());
		ImGui::PopID();
	}
	ImGui::PopID();
}

namespace {

const char* TextureTypeLabel(rhi::TextureType type) {
	switch (type) {
		case rhi::TextureType::Tex2D:        return "2D";
		case rhi::TextureType::Tex2DArray:   return "2DArray";
		case rhi::TextureType::Tex3D:        return "3D";
		case rhi::TextureType::TexCube:      return "Cube";
		case rhi::TextureType::TexCubeArray: return "CubeArray";
	}
	return "2D";
}

const char* FormatLabel(rhi::Format fmt) {
	switch (fmt) {
		case rhi::Format::RGB8_UNORM:  return "RGB8";
		case rhi::Format::RGBA8_UNORM: return "RGBA8";
		case rhi::Format::RG16F:       return "RG16F";
		case rhi::Format::RGB16F:      return "RGB16F";
		case rhi::Format::RGBA16F:     return "RGBA16F";
		case rhi::Format::RGBA32F:     return "RGBA32F";
		case rhi::Format::D24_UNORM:   return "D24";
		case rhi::Format::D32F:        return "D32F";
		default:                       return "Unknown";
	}
}

bool IsDepthPreviewFormat(rhi::Format fmt) {
	return fmt == rhi::Format::D24_UNORM || fmt == rhi::Format::D32F;
}

} // namespace

void Editor::DrawRenderGraphContent(const rg::RenderGraph& graph, rg::RGDebugPreviewState& previewState) {
	ImGui::PushID("RenderGraph");

	ImGui::Text("Passes: %u Executed / %u Total (%u Culled)  |  Transient Pool: %u",
		graph.GetExecutedPassCount(),
		graph.GetTotalPassCount(),
		graph.GetCulledPassCount(),
		graph.GetTransientPoolSize());

	if (ImGui::Button("Dump DAG & Sync2 Barriers to Log", ImVec2(-FLT_MIN, 0.0f))) {
		previewState.dumpGraphNextFrame = true;
	}

	ImGui::SeparatorText("RenderGraph Debug Preview");
	const auto& debugTextures = graph.GetDebugTextures();
	const rg::RGDebugTextureInfo* activeInfo = nullptr;
	for (const auto& info : debugTextures) {
		if (info.name == previewState.selectedTextureName) {
			activeInfo = &info;
			break;
		}
	}

	const char* comboPreview = previewState.selectedTextureName.empty()
		? "None (Main Output)"
		: previewState.selectedTextureName.c_str();

	if (ImGui::BeginCombo("Intermediate Texture", comboPreview)) {
		if (ImGui::Selectable("None (Main Output)", previewState.selectedTextureName.empty())) {
			previewState.selectedTextureName.clear();
		}
		for (const auto& info : debugTextures) {
			char itemLabel[256];
			if (info.depthOrLayers > 1) {
				snprintf(itemLabel, sizeof(itemLabel), "%s  [%s %s %ux%ux%u%s]",
					info.name.c_str(), TextureTypeLabel(info.type), FormatLabel(info.format),
					info.width, info.height, info.depthOrLayers, info.imported ? " Imported" : "");
			} else {
				snprintf(itemLabel, sizeof(itemLabel), "%s  [%s %s %ux%u%s]",
					info.name.c_str(), TextureTypeLabel(info.type), FormatLabel(info.format),
					info.width, info.height, info.imported ? " Imported" : "");
			}
			const bool isSelected = (previewState.selectedTextureName == info.name);
			if (ImGui::Selectable(itemLabel, isSelected)) {
				previewState.selectedTextureName = info.name;
				previewState.layerOrSlice = 0;
				previewState.mipLevel = 0;
			}
			if (isSelected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}

	if (!previewState.selectedTextureName.empty()) {
		ImGui::Checkbox("Fullscreen Preview", &previewState.fullscreen);
		if (!previewState.fullscreen) {
			ImGui::SameLine();
			ImGui::SetNextItemWidth(160.0f);
			ImGui::SliderFloat("PiP Size", &previewState.pipScale, 0.20f, 0.75f, "%.2f");
		}

		if (activeInfo) {
			const int maxSlices = (activeInfo->type == rhi::TextureType::TexCubeArray)
				? std::max(static_cast<int>(activeInfo->depthOrLayers) / 6, 1)
				: std::max(static_cast<int>(activeInfo->depthOrLayers), 1);
			if (maxSlices > 1) {
				ImGui::SliderInt("Layer / Slice", &previewState.layerOrSlice, 0, maxSlices - 1);
			}
			if (activeInfo->type == rhi::TextureType::TexCube || activeInfo->type == rhi::TextureType::TexCubeArray) {
				ImGui::Combo("Cubemap Face", &previewState.cubeFace, "+X\0-X\0+Y\0-Y\0+Z\0-Z\0");
			}
			if (activeInfo->mipLevels > 1) {
				ImGui::SliderInt("Mip Level", &previewState.mipLevel, 0, static_cast<int>(activeInfo->mipLevels) - 1);
			}

			if (IsDepthPreviewFormat(activeInfo->format)) {
				ImGui::Checkbox("Contrast-Stretch Depth", &previewState.remapDepth);
				if (previewState.remapDepth) {
					ImGui::SliderFloat("Depth Contrast", &previewState.depthPower, 1.0f, 256.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
				}
			} else {
				ImGui::Combo("Channels", &previewState.channelMode, "Auto\0Red\0Green\0Blue\0Alpha\0");
				ImGui::Checkbox("HDR Reinhard Preview", &previewState.tonemapHDR);
				ImGui::SliderFloat("Preview Exposure", &previewState.exposure, -8.0f, 8.0f, "%.2f EV");
			}
		}
	}

	if (ImGui::TreeNode("Compiled Pass DAG & Derived Sync2 Barriers")) {
		const auto& passStats = graph.GetPassStats();
		for (size_t i = 0; i < passStats.size(); ++i) {
			const rg::RGPassStats& ps = passStats[i];
			if (ps.culled) {
				ImGui::TextDisabled("[CULLED] %s", ps.name.c_str());
			} else {
				ImGui::BulletText("%s (%zu barriers)", ps.name.c_str(), ps.barriers.size());
				if (!ps.barriers.empty() && ImGui::IsItemHovered()) {
					ImGui::BeginTooltip();
					for (const std::string& b : ps.barriers) {
						ImGui::TextUnformatted(b.c_str());
					}
					ImGui::EndTooltip();
				}
			}
		}
		ImGui::TreePop();
	}

	ImGui::PopID();
}

void Editor::BeginRenderGraph(const rg::RenderGraph& graph, rg::RGDebugPreviewState& previewState) {
	if (!ImGui::CollapsingHeader("RenderGraph")) return;
	DrawRenderGraphContent(graph, previewState);
}
