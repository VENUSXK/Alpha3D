#include "core/Editor.h"


#include <algorithm>
#include <cctype>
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

namespace {

std::string ToLowerCopy(const std::string& input) {
    std::string out = input;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

} // namespace

void Editor::Init(Window* window)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.IniFilename = "imgui.ini";
    io.IniSavingRate = 1.0f;

	currentScale = window->GetCurrentScale();

	this->font_name = "assets/fonts/Inter-Medium.ttf";
	this->font_small = io.Fonts->AddFontFromFileTTF(this->font_name.c_str(), 13.f * currentScale);
	this->font_overlay = io.Fonts->AddFontFromFileTTF("assets/fonts/JetBrainsMono-Bold.ttf", 26.f * currentScale);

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
	this->font_overlay = io.Fonts->AddFontFromFileTTF("assets/fonts/JetBrainsMono-Bold.ttf", 26.f * newScale);
	io.FontDefault = font_small;

	currentScale = newScale;
	LOG_INFO("Editor UI scale changed to {}", currentScale);
}

Editor::~Editor()
{
    if (!m_initialized) return;
    if (ImGui::GetCurrentContext() && ImGui::GetFrameCount() > 0) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.IniFilename && io.IniFilename[0] != '\0') {
            ImGui::SaveIniSettingsToDisk(io.IniFilename);
        }
    }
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

    ImGui::SetNextWindowPos(ImVec2(displaySize.x, 0.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.98f, 0.82f, 0.16f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1.0f));

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoMove;

    if (font_overlay) ImGui::PushFont(font_overlay);
    if (ImGui::Begin("##StatusOverlay", nullptr, flags)) {
        const std::string lowerBackend = backendLabel ? ToLowerCopy(backendLabel) : "rhi";
        ImGui::Text("%s %dx%d %.0ffps %.1fms",
            lowerBackend.c_str(),
            width,
            height,
            fps,
            avgMs);
    }
    ImGui::End();
    if (font_overlay) ImGui::PopFont();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(4);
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
	if (!ImGui::CollapsingHeader("terrain")) return;
}


void Editor::DrawCameraContent(Camera& camera) {
	ImGui::PushID("Camera");
	ImGui::SeparatorText("view");
	auto fovToMm = [](float fov_deg, float sensor_diag = 43.27f) -> float {
		float fov_rad = glm::radians(fov_deg);
		return (sensor_diag / 2.0f) / std::tan(fov_rad / 2.0f);
	};
	auto mmToFov = [](float mm, float sensor_diag = 43.27f) -> float {
		return glm::degrees(2.0f * std::atan((sensor_diag / 2.0f) / mm));
	};
	float fov = camera.GetFov();
	float mm = fovToMm(fov);
	if (ImGui::SliderFloat("focal length", &mm, fovToMm(170.0f), fovToMm(10.0f), "%.1f mm")) {
		mm = glm::clamp(mm, 1.0f, 500.0f); // 防止极端值
		camera.SetFov(mmToFov(mm));
	}
	ImGui::SeparatorText("movement");
	glm::vec3 position = camera.GetPosition();
	if (ImGui::InputFloat3("position", &position.x, "%.2f")) {
		camera.SetPosition(position);
	}
	glm::vec3 direction = camera.GetDirection();
	if (ImGui::InputFloat3("direction", &direction.x, "%.3f")) {
		camera.SetDirection(direction);
	}
	ImGui::InputFloat("speed", &camera.moveSpeed, 0.5f, 1.0f, "%.1f");
	ImGui::PopID();
}

void Editor::BeginCamera(Camera & camera) {
	if (!ImGui::CollapsingHeader("camera", ImGuiTreeNodeFlags_DefaultOpen)) return;
	DrawCameraContent(camera);
}

void Editor::BeginGTAO(GTAO& gtao) {
	if (!ImGui::CollapsingHeader("ambient occlusion (gtao)", ImGuiTreeNodeFlags_DefaultOpen)) return;
	ImGui::PushID("GTAO");
	ImGui::Checkbox("enable gtao", &gtao.enabled);
	ImGui::BeginDisabled(!gtao.enabled);
	ImGui::SliderFloat("radius", &gtao.radius, 0.2f, 50.0f, "%.2f m");
	ImGui::SliderFloat("strength", &gtao.strength, 0.0f, 10.0f, "%.2f");
	ImGui::Checkbox("multi-bounce", &gtao.multiBounce);
	ImGui::Checkbox("debug view (ao only)", &gtao.debugView);
	ImGui::EndDisabled();
	ImGui::SeparatorText("screen-space contact shadows");
	ImGui::Checkbox("enable contact shadows", &gtao.enableContactShadows);
	ImGui::BeginDisabled(!gtao.enableContactShadows);
	ImGui::SliderFloat("ray length", &gtao.contactShadowLength, 0.05f, 10.0f, "%.2f m");
	ImGui::SliderFloat("thickness", &gtao.contactShadowThickness, 0.01f, 3.0f, "%.2f m");
	ImGui::EndDisabled();
	ImGui::PopID();
}

void Editor::BeginPostProcess(PostProcess& postProcess) {
	if (!ImGui::CollapsingHeader("post process", ImGuiTreeNodeFlags_DefaultOpen)) return;
	ImGui::PushID("Post Process");
	ImGui::Combo("tone mapping", &postProcess.toneMappingMode, "reinhard\0aces filmic\0");
	ImGui::SliderFloat("exposure", &postProcess.exposure, -10.0f, 10.0f, "%.2f ev");
	ImGui::SliderFloat("gamma", &postProcess.gamma, 1.0f, 3.0f, "%.2f");
	ImGui::SeparatorText("temporal anti-aliasing (taa)");
	if (ImGui::Checkbox("enable taa", &postProcess.enableTAA)) {
		postProcess.ResetTAAHistory();
	}
	ImGui::BeginDisabled(!postProcess.enableTAA);
	ImGui::SliderFloat("taa blend", &postProcess.taaBlend, 0.005f, 1.0f, "%.3f");
	ImGui::SliderFloat("taa variance gamma", &postProcess.taaVarianceGamma, 0.10f, 5.0f, "%.2f");
	ImGui::EndDisabled();
	ImGui::SeparatorText("hdr bloom");
	ImGui::Checkbox("enable bloom", &postProcess.enableBloom);
	ImGui::BeginDisabled(!postProcess.enableBloom);
	ImGui::SliderFloat("bloom threshold", &postProcess.bloomThreshold, 0.0f, 10.0f, "%.2f");
	ImGui::SliderFloat("bloom soft knee", &postProcess.bloomSoftKnee, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("bloom intensity", &postProcess.bloomIntensity, 0.0f, 1.5f, "%.3f");
	ImGui::SliderFloat("bloom scatter", &postProcess.bloomScatter, 0.10f, 0.95f, "%.2f");
	ImGui::SliderFloat("bloom filter radius", &postProcess.bloomFilterRadius, 0.5f, 2.5f, "%.2f px");
	ImGui::SliderFloat("bloom max brightness", &postProcess.bloomMaxBrightness, 2.0f, 128.0f, "%.1f");
	ImGui::EndDisabled();
	ImGui::PopID();
}

void Editor::DrawCaptureContent(Capture& capture) {
	ImGui::PushID("Capture");
	const int maxTextureSize = rhi::HasDevice()
		? static_cast<int>(rhi::GetDevice().GetCapabilities().maxTextureDimension2D)
		: 16384;
	ImGui::InputInt("width", &capture.width); ImGui::InputInt("height", &capture.height);
	capture.width = std::clamp(capture.width, 1, maxTextureSize); capture.height = std::clamp(capture.height, 1, maxTextureSize);
	ImGui::InputText("output directory", capture.outputDirectory, sizeof(capture.outputDirectory));
	ImGui::InputText("file name", capture.fileName, sizeof(capture.fileName));
	ImGui::Checkbox("show frame", &capture.showFrame);
	if (ImGui::Button("capture", ImVec2(-FLT_MIN, 0.0f))) capture.Request();
	if (!capture.GetStatus().empty()) {
		const std::string lowerStatus = ToLowerCopy(capture.GetStatus());
		ImGui::TextWrapped("%s", lowerStatus.c_str());
	}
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
	if (ImGui::CollapsingHeader("capture")) {
		DrawCaptureContent(capture);
	}
	DrawCaptureGuideOverlay(capture);
}

void Editor::BeginDetails(GameObject& game_object) {
	if (!ImGui::CollapsingHeader("details")) return;
	Transform& transform = game_object.GetTransform();
	ImGui::PushID("Details");
	const std::string lowerName = ToLowerCopy(game_object.GetName());
	ImGui::Text("%s", lowerName.c_str());
	ImGui::SeparatorText("transform");
	glm::vec3 position = transform.position;
	if (ImGui::DragFloat3("location", &position.x, 0.05f, -FLT_MAX, +FLT_MAX, "%.2f m")) {
		transform.SetPosition(position);
	}
	glm::vec3 rotation = transform.rotation;
	if (ImGui::DragFloat3("rotation", &rotation.x, 0.2f, -FLT_MAX, +FLT_MAX, "%.1f deg")) {
		transform.SetRotation(rotation);
	}
	glm::vec3 scale = transform.scale;
	if (ImGui::DragFloat3("scale", &scale.x, 0.05f, -FLT_MAX, +FLT_MAX, "%.3f")) {
		transform.SetScale(scale);
	}
	if (game_object.light || game_object.pbr_custom_component) {
		ImGui::SeparatorText("inspector");
		if (game_object.light) {
			static float light_intensity_low = 0.0f, light_intensity_high = 20.0f;
			ImGui::ColorEdit3("color##1", (float*)&(*game_object.light).color, ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Float);
			ImGui::SliderScalar("intensity", ImGuiDataType_Float, &(*game_object.light).intensity, &light_intensity_low, &light_intensity_high, "%.1f lm");
		}
		if (game_object.pbr_custom_component) {
			static float pbr_roughness_low = 0.01f, pbr_roughness_high = 1.0f;
			static float pbr_metallic_low = 0.0f, pbr_metallic_high = 1.0f;
			ImGui::ColorEdit3("albedo##pbr_albedo", (float*)&(*game_object.pbr_custom_component).albedo, ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Float);
			ImGui::SliderScalar("roughness", ImGuiDataType_Float, &(*game_object.pbr_custom_component).roughness, &pbr_roughness_low, &pbr_roughness_high, "%.2f");
			ImGui::SliderScalar("metallic", ImGuiDataType_Float, &(*game_object.pbr_custom_component).metallic, &pbr_metallic_low, &pbr_metallic_high, "%.2f");
		}
	}
	ImGui::PopID();
}

void Editor::BeginScene(Scene& scene) {
	if (!ImGui::CollapsingHeader("scene", ImGuiTreeNodeFlags_DefaultOpen)) return;
	ImGui::PushID("Scene");
	const auto& objects = scene.GetGameObjects();
	GameObject* selected = scene.GetSelected();
	if (!selected && !objects.empty()) {
		scene.SetSelected(objects.front()->GetID());
		selected = scene.GetSelected();
	}

	const std::string previewName = selected ? ToLowerCopy(selected->GetName()) : "none";
	if (ImGui::BeginCombo("gameobject", previewName.c_str())) {
		for (const auto& object : objects) {
			ImGui::PushID(static_cast<int>(object->GetID()));
			const bool isSelected = (object.get() == selected);
			const std::string itemLabel = ToLowerCopy(object->GetName());
			if (ImGui::Selectable(itemLabel.c_str(), isSelected)) {
				scene.SetSelected(object->GetID());
				selected = object.get();
			}
			if (isSelected) ImGui::SetItemDefaultFocus();
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}

	if (selected) {
		Transform& transform = selected->GetTransform();
		ImGui::SeparatorText("transform");
		glm::vec3 position = transform.position;
		if (ImGui::DragFloat3("location", &position.x, 0.05f, -FLT_MAX, +FLT_MAX, "%.2f m")) {
			transform.SetPosition(position);
		}
		glm::vec3 rotation = transform.rotation;
		if (ImGui::DragFloat3("rotation", &rotation.x, 0.2f, -FLT_MAX, +FLT_MAX, "%.1f deg")) {
			transform.SetRotation(rotation);
		}
		glm::vec3 scale = transform.scale;
		if (ImGui::DragFloat3("scale", &scale.x, 0.05f, -FLT_MAX, +FLT_MAX, "%.3f")) {
			transform.SetScale(scale);
		}

		if (selected->light || selected->pbr_custom_component) {
			ImGui::SeparatorText("properties");
			if (selected->light) {
				static float light_intensity_low = 0.0f, light_intensity_high = 20.0f;
				ImGui::ColorEdit3("color##go_light", (float*)&(*selected->light).color, ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Float);
				ImGui::SliderScalar("intensity##go_light", ImGuiDataType_Float, &(*selected->light).intensity, &light_intensity_low, &light_intensity_high, "%.1f lm");
			}
			if (selected->pbr_custom_component) {
				static float pbr_roughness_low = 0.01f, pbr_roughness_high = 1.0f;
				static float pbr_metallic_low = 0.0f, pbr_metallic_high = 1.0f;
				ImGui::ColorEdit3("albedo##go_pbr", (float*)&(*selected->pbr_custom_component).albedo, ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_Float);
				ImGui::SliderScalar("roughness##go_pbr", ImGuiDataType_Float, &(*selected->pbr_custom_component).roughness, &pbr_roughness_low, &pbr_roughness_high, "%.2f");
				ImGui::SliderScalar("metallic##go_pbr", ImGuiDataType_Float, &(*selected->pbr_custom_component).metallic, &pbr_metallic_low, &pbr_metallic_high, "%.2f");
			}
		}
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
	if (ImGui::Checkbox("profiling", &enabled)) profiler.SetEnabled(enabled);
	ImGui::SameLine();
	bool paused = profiler.IsPaused();
	if (ImGui::Checkbox("pause", &paused)) profiler.SetPaused(paused);
	ImGui::SameLine();
	if (ImGui::Button("reset")) profiler.Reset();
	ImGui::SameLine();
	const double averageFrameMs = profiler.GetAverageWallFrameMs();
	const double averageFps = averageFrameMs > 0.0 ? 1000.0 / averageFrameMs : 0.0;
	ImGui::Text("frame avg: %.2f ms  |  fps avg: %.1f", averageFrameMs, averageFps);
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
	ImGui::SeparatorText("frame regions");
	if (ImGui::BeginTable("Frame regions", 5, flags, ImVec2(0.0f, 260.0f))) {
		ImGui::TableSetupColumn("region", ImGuiTableColumnFlags_WidthStretch, 2.5f);
		ImGui::TableSetupColumn("cpu", ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn("gpu", ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn("avg gpu", ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn("gpu avg load", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableHeadersRow();
		for (const auto& region : stats) {
			if (region.name.rfind("One-time/", 0) == 0) continue;
			ImGui::PushID(region.name.c_str());
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			const std::string lowerRegion = ToLowerCopy(region.name);
			ImGui::TextUnformatted(lowerRegion.c_str());
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("gpu min %.3f ms, max %.3f ms\n%llu cpu / %llu gpu samples",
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
		ImGui::SeparatorText("one-time tasks");
		if (ImGui::BeginTable("One-time tasks", 4,
			ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
			ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
			ImGui::TableSetupColumn("task", ImGuiTableColumnFlags_WidthStretch, 2.5f);
			ImGui::TableSetupColumn("cpu", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			ImGui::TableSetupColumn("gpu", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			ImGui::TableSetupColumn("avg gpu", ImGuiTableColumnFlags_WidthFixed, 85.0f);
			ImGui::TableHeadersRow();
			for (const auto& task : stats) {
				constexpr const char* prefix = "One-time/";
				if (task.name.rfind(prefix, 0) != 0) continue;
				ImGui::PushID(task.name.c_str());
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				const std::string lowerTask = ToLowerCopy(task.name.c_str() + std::char_traits<char>::length(prefix));
				ImGui::TextUnformatted(lowerTask.c_str());
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("gpu min %.3f ms, max %.3f ms\n%llu samples",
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
	if (!ImGui::CollapsingHeader("performance")) return;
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
	if (!ImGui::CollapsingHeader("sun light", ImGuiTreeNodeFlags_DefaultOpen)) return false;
	ImGui::PushID("Sun Light");
	ImGui::SeparatorText("day / night cycle");
	ImGui::Checkbox("auto day/night cycle", &sunLight.autoCycle);
	ImGui::SliderFloat("cycle speed", &sunLight.cycleSpeedDegPerSec, -30.0f, 30.0f, "%.2f deg/s");
	orbitChanged |= ImGui::SliderFloat("orbit angle", &sunLight.orbitAngle, 0.0f, 360.0f, "%.1f deg");
	orbitChanged |= ImGui::SliderFloat("orbit tilt (lat)", &sunLight.orbitTilt, -80.0f, 80.0f, "%.1f deg");
	orbitChanged |= ImGui::DragFloat("orbit azimuth", &sunLight.orbitAzimuth, 0.5f, -180.0f, 180.0f, "%.1f deg");

	ImGui::SeparatorText("sun");
	directionChanged |= ImGui::DragFloat("longitude", &sunLight.longitude, 0.5f, -180.0f, 180.0f, "%.1f deg");
	directionChanged |= ImGui::DragFloat("latitude", &sunLight.latitude, 0.5f, -90.0f, 90.0f, "%.1f deg");
	sunLight.latitude = glm::clamp(sunLight.latitude, -90.0f, 90.0f);
	if (ImGui::ColorEdit3("base color", &sunLight.baseColor.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)) {
		sunLight.MarkColorDirty();
		parametersChanged = true;
	}
	parametersChanged |= ImGui::SliderFloat("intensity", &sunLight.intensity, 0.0f, 100.0f, "%.1f");
	ImGui::SliderFloat("disk half-angle", &sunLight.diskAngularRadiusDeg, 0.15f, 1.0f, "%.2f deg");
	ImGui::SliderFloat("disk hdr luminance", &sunLight.diskIntensity, 0.0f, 300.0f, "%.1f");

	ImGui::SeparatorText("moon");
	parametersChanged |= ImGui::SliderFloat("moon intensity", &sunLight.moonIntensity, 0.0f, 5.0f, "%.2f");

	if (orbitChanged) {
		sunLight.ApplyOrbitAngle();
		parametersChanged = true;
	} else if (directionChanged) {
		sunLight.UpdateDirection();
		parametersChanged = true;
	}

	ImGui::SeparatorText("shadows (csm + pcss)");
	ImGui::Checkbox("use pcss", &sunLight.usePCSS);
	ImGui::SliderFloat("shadow softness", &sunLight.shadowLightSize, 0.005f, 0.15f, "%.3f");
	ImGui::PopID();
	return parametersChanged;
}

void Editor::BeginPointLights(std::vector<PointLight>& pointLights, int& penumbraLight, bool* autoNightLights, float nightLightFactor) {
	if (pointLights.empty()) return;
	if (!ImGui::CollapsingHeader("lamp light", ImGuiTreeNodeFlags_DefaultOpen)) return;
	ImGui::PushID("Point Lights");
	if (autoNightLights) {
		ImGui::Checkbox("auto night lights (dusk -> dawn)", autoNightLights);
		if (*autoNightLights) {
			const char* phaseLabel = (nightLightFactor <= 0.001f)
				? "daytime - off"
				: (nightLightFactor >= 0.999f ? "night - on" : "twilight fade");
			ImGui::TextDisabled("active output: %.0f%% (%s)", nightLightFactor * 100.0f, phaseLabel);
		}
	}
	ImGui::RadioButton("normal lighting", &penumbraLight, -1);
	ImGui::TextDisabled("penumbra in meters: red = width, green = height (1.0 = 5 m)");
	for (size_t i = 0; i < pointLights.size(); ++i) {
		PointLight& light = pointLights[i];
		ImGui::PushID(static_cast<int>(i));
		const std::string lowerLightName = ToLowerCopy(light.name);
		ImGui::SeparatorText(lowerLightName.c_str());
		ImGui::RadioButton("show pcss penumbra", &penumbraLight, static_cast<int>(i));
		ImGui::Checkbox("enabled", &light.enabled);
		ImGui::DragFloat("width", &light.width, 0.1f, 0.2f, 30.0f, "%.2f m");
		ImGui::DragFloat("height", &light.height, 0.1f, 0.2f, 30.0f, "%.2f m");
		ImGui::SliderFloat("barn angle x", &light.barnAngleX, 5.0f, 85.0f, "%.1f deg");
		ImGui::SliderFloat("barn angle y", &light.barnAngleY, 5.0f, 85.0f, "%.1f deg");
		ImGui::SliderFloat("barn softness", &light.barnSoftness, 0.02f, 0.9f, "%.2f");
		ImGui::ColorEdit3("color", &light.color.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
		ImGui::DragFloat("intensity", &light.intensity, 2.0f, 0.0f, 2000.0f, "%.1f");
		ImGui::DragFloat("range", &light.range, 5.0f, 1.0f, 2000.0f, "%.0f m");
		ImGui::SliderFloat("beam strength", &light.beamStrength, 0.0f, 5.0f, "%.2fx");
		ImGui::PopID();
	}
	ImGui::PopID();
}

bool Editor::BeginSkyAtmosphere(SkyAtmosphere& sky) {
	SkyAtmosphereParams& p = sky.parameters;
	bool parametersChanged = false;
	if (!ImGui::CollapsingHeader("sky atmosphere", ImGuiTreeNodeFlags_DefaultOpen)) return false;
	ImGui::PushID("Sky Atmosphere");
	ImGui::SeparatorText("planet");
	parametersChanged |= ImGui::DragFloat("camera height", &p.cameraHeight, 100.0f, 1.0f, 1000000.0f, "%.0f m");
	parametersChanged |= ImGui::DragFloat("planet radius", &p.planetRadius, 1000.0f, 1.0f, FLT_MAX, "%.0f m");
	parametersChanged |= ImGui::DragFloat("atmosphere radius", &p.atmosphereRadius, 1000.0f, p.planetRadius + 1.0f, FLT_MAX, "%.0f m");
	p.atmosphereRadius = glm::max(p.atmosphereRadius, p.planetRadius + 1.0f);
	ImGui::SeparatorText("scattering");
	parametersChanged |= ImGui::Checkbox("use rayleigh scattering", &p.useRayleigh);
	parametersChanged |= ImGui::Checkbox("use mie scattering", &p.useMie);
	parametersChanged |= ImGui::Checkbox("use absorption", &p.useAbsorption);
	ImGui::SeparatorText("ray marching");
	parametersChanged |= ImGui::SliderInt("primary steps", &p.primarySteps, 1, 1024);
	parametersChanged |= ImGui::SliderInt("light steps", &p.lightSteps, 1, 128);
	ImGui::SeparatorText("acceleration");
	parametersChanged |= ImGui::Checkbox("use transmittance lut", &p.useTransmittanceLUT);
	parametersChanged |= ImGui::SliderInt("transmittance lut steps", &p.transmittanceLUTSteps, 8, 256);
	parametersChanged |= ImGui::Checkbox("use multi-scattering lut", &p.useMultiScatteringLUT);
	parametersChanged |= ImGui::SliderFloat("multi-scattering factor", &p.multiScatteringFactor, 0.0f, 2.0f, "%.2f");
	parametersChanged |= ImGui::Checkbox("use sky-view lut", &p.useSkyViewLUT);
	ImGui::SeparatorText("aerial perspective");
	parametersChanged |= ImGui::Checkbox("use aerial perspective", &p.useAerialPerspective);
	float mieCoefficient = p.mieBeta.x * 1000000.0f;
	if (ImGui::SliderFloat("mie coefficient", &mieCoefficient, 0.0f, 200.0f, "%.1f")) {
		p.mieBeta = glm::vec3(mieCoefficient * 0.000001f);
		parametersChanged = true;
	}
	parametersChanged |= ImGui::SliderFloat("mie height", &p.mieHeight, 100.0f, 5000.0f, "%.0f m");
	parametersChanged |= ImGui::SliderFloat("mie g", &p.mieG, 0.0f, 0.95f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("mie corona lobe", &p.coronaStrength, 0.0f, 0.5f, "%.2f");
	parametersChanged |= ImGui::DragFloat("max distance", &p.aerialPerspectiveMaxDistance, 100.0f, 1000.0f, 100000.0f, "%.0f m");
	ImGui::SliderFloat("object distance scale", &p.objectAerialPerspectiveDistanceScale, 0.1f, 10.0f, "%.2fx");
	if (parametersChanged) sky.MarkParametersDirty();
	ImGui::PopID();
	return parametersChanged;
}

bool Editor::BeginVolumetricCloud(VolumetricCloud& cloud) {
	VolumetricCloudParameters& p = cloud.parameters;
	bool parametersChanged = false;
	if (!ImGui::CollapsingHeader("volumetric cloud", ImGuiTreeNodeFlags_DefaultOpen)) return false;
	ImGui::PushID("Volumetric Cloud");
	ImGui::SeparatorText("density");
	parametersChanged |= ImGui::DragFloat("density scale", &p.densityScale, 0.005f, 0.0f, 2.0f, "%.3f");
	parametersChanged |= ImGui::DragFloat("extinction", &p.extinction, 0.005f, 0.0f, 2.0f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("cloud opacity", &p.cloudOpacity, 0.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("cloud map");
	parametersChanged |= ImGui::DragFloat("cloud map scale", &p.cloudMapScale, 100.0f, 100.0f, 1000000.0f, "%.0f m");
	parametersChanged |= ImGui::SliderFloat("coverage blend", &p.cloudCoverageBlend, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::Checkbox("animate coverage blend", &p.animateCoverageBlend);
	parametersChanged |= ImGui::SliderFloat("coverage variation", &p.coverageBlendAmplitude, 0.0f, 0.5f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("coverage speed", &p.coverageBlendSpeed, 0.001f, 10.0f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("anvil bias", &p.anvilBias, -1.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("height shaping");
	parametersChanged |= ImGui::Checkbox("use height profile", &p.useHeightProfile);
	parametersChanged |= ImGui::Checkbox("use base reduction", &p.useBaseReduction);
	bool heightProfileChanged = false;
	heightProfileChanged |= ImGui::DragFloat4("stratus profile", &p.stratusProfile.x, 0.01f, 0.0f, 1.0f, "%.2f");
	heightProfileChanged |= ImGui::DragFloat4("stratocumulus profile", &p.stratocumulusProfile.x, 0.01f, 0.0f, 1.0f, "%.2f");
	heightProfileChanged |= ImGui::DragFloat4("cumulus profile", &p.cumulusProfile.x, 0.01f, 0.0f, 1.0f, "%.2f");
	if (heightProfileChanged) {
		auto constrainProfile = [](glm::vec4& profile) {
			profile.x = glm::clamp(profile.x, 0.0f, 0.997f); profile.y = glm::clamp(profile.y, profile.x + 0.001f, 0.998f);
			profile.z = glm::clamp(profile.z, profile.y, 0.999f); profile.w = glm::clamp(profile.w, profile.z + 0.001f, 1.0f);
		};
		constrainProfile(p.stratusProfile); constrainProfile(p.stratocumulusProfile);
		constrainProfile(p.cumulusProfile);
		parametersChanged = true;
	}
	ImGui::SeparatorText("noise");
	parametersChanged |= ImGui::Checkbox("use low frequency noise", &p.useLowFreqNoise);
	parametersChanged |= ImGui::DragFloat("low frequency noise scale", &p.lowFreqNoiseScale, 10.0f, 10.0f, 100000.0f, "%.0f m");
	parametersChanged |= ImGui::Checkbox("use high frequency noise", &p.useHighFreqNoise);
	parametersChanged |= ImGui::DragFloat("high frequency noise scale", &p.highFreqNoiseScale, 5.0f, 1.0f, 10000.0f, "%.0f m");
	parametersChanged |= ImGui::SliderFloat("erosion strength", &p.erosionStrength, 0.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("wind animation");
	parametersChanged |= ImGui::DragFloat3("wind direction", &p.windDirection.x, 0.01f, -1.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::DragFloat("wind speed", &p.windSpeed, 1.0f, 0.0f, 500.0f, "%.1f m/s");
	parametersChanged |= ImGui::DragFloat("noise speed", &p.noiseSpeed, 1.0f, 0.0f, 1000.0f, "%.1f m/s");
	parametersChanged |= ImGui::DragFloat("cloud top offset", &p.cloudTopOffset, 10.0f, -10000.0f, 10000.0f, "%.0f m");
	ImGui::SeparatorText("lighting");
	parametersChanged |= ImGui::SliderFloat("sun light multiplier", &p.sunLightMultiplier, 0.0f, 10.0f, "%.2fx");
	parametersChanged |= ImGui::Checkbox("cast cloud shadow", &p.castCloudShadow);
	parametersChanged |= ImGui::SliderFloat("cloud shadow strength", &p.cloudShadowStrength, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("ground shadow scale", &p.cloudGroundShadowScale, 0.0f, 2.0f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("ground shadow threshold", &p.cloudGroundShadowThreshold, 0.0f, 0.8f, "%.3f");
	parametersChanged |= ImGui::SliderFloat("ground shadow min light", &p.cloudGroundShadowMin, 0.0f, 1.0f, "%.2f");
	ImGui::SeparatorText("volumetric god rays");
	parametersChanged |= ImGui::Checkbox("enable god rays", &p.enableGodRays);
	float densityScaled = p.godRayDensity * 10000.0f;
	if (ImGui::SliderFloat("god ray density", &densityScaled, 0.0f, 10.0f, "%.2f")) {
		p.godRayDensity = densityScaled * 0.0001f;
		parametersChanged = true;
	}
	parametersChanged |= ImGui::SliderFloat("god ray anisotropy (g)", &p.godRayAnisotropy, 0.0f, 0.95f, "%.2f");
	parametersChanged |= ImGui::DragFloat("god ray max distance", &p.godRayMaxDistance, 200.0f, 500.0f, 40000.0f, "%.0f m");
	parametersChanged |= ImGui::DragFloat("god ray height falloff", &p.godRayHeightFalloff, 50.0f, 100.0f, 5000.0f, "%.0f m");
	ImGui::SeparatorText("ray marching");
	parametersChanged |= ImGui::SliderInt("primary steps", &p.primarySteps, 8, 256);
	parametersChanged |= ImGui::SliderInt("light steps", &p.lightSteps, 1, 6);
	parametersChanged |= ImGui::SliderFloat("ray jitter", &p.rayJitterStrength, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("transmittance cutoff", &p.transmittanceCutoff, 0.0001f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic);
	ImGui::SeparatorText("nubis lighting");
	parametersChanged |= ImGui::SliderFloat("phase g", &p.phaseG, -0.95f, 0.95f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("silver intensity", &p.silverIntensity, 0.0f, 5.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("silver spread", &p.silverSpread, 0.0f, 0.99f, "%.2f");
	ImGui::SeparatorText("multiple scattering");
	parametersChanged |= ImGui::SliderInt("octaves (n)", &p.multiScatterOctaves, 1, 4);
	parametersChanged |= ImGui::SliderFloat("extinction (b)", &p.multiScatterExtinction, 0.05f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("attenuation (a <= b)", &p.multiScatterAttenuation, 0.0f, p.multiScatterExtinction, "%.2f");
	p.multiScatterAttenuation = glm::min(p.multiScatterAttenuation, p.multiScatterExtinction);
	parametersChanged |= ImGui::SliderFloat("eccentricity (c)", &p.multiScatterEccentricity, 0.0f, 1.0f, "%.2f");
	parametersChanged |= ImGui::SliderFloat("top density exponent", &p.heightExponentTop, 0.1f, 3.0f, "%.2f");
	parametersChanged |= ImGui::Checkbox("use vertical probability", &p.useVerticalProbability);
	parametersChanged |= ImGui::SliderFloat("lighting density lod scale", &p.lightingDensityLodScale, 0.5f, 2.0f, "%.1fx");
	ImGui::SeparatorText("aerial perspective");
	parametersChanged |= ImGui::SliderFloat("distance scale", &p.aerialPerspectiveDistanceScale, 0.1f, 10.0f, "%.2fx");
	ImGui::SeparatorText("cloud volume");
	glm::vec3 scale = p.cloudMapVolumeScale;
	glm::vec3 translation = p.cloudMapVolumeTranslation;
	bool transformChanged = false;
	transformChanged |= ImGui::DragFloat3("volume scale", &scale.x, 100.0f, 1.0f, 1000000.0f, "%.0f m");
	transformChanged |= ImGui::DragFloat3("volume translation", &translation.x, 10.0f, -1000000.0f, 1000000.0f, "%.0f m");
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
	if (!ImGui::CollapsingHeader("scene")) return;
	ImGui::PushID("Scene");
	GameObject* selected = scene.GetSelected();
	for (const auto& object : scene.GetGameObjects()) {
		ImGui::PushID(object->GetID());
		const std::string lowerName = ToLowerCopy(object->GetName());
		if (ImGui::Selectable(lowerName.c_str(), object.get() == selected)) scene.SetSelected(object->GetID());
		ImGui::PopID();
	}
	ImGui::PopID();
}

namespace {

const char* TextureTypeLabel(rhi::TextureType type) {
	switch (type) {
		case rhi::TextureType::Tex2D:        return "2d";
		case rhi::TextureType::Tex2DArray:   return "2darray";
		case rhi::TextureType::Tex3D:        return "3d";
		case rhi::TextureType::TexCube:      return "cube";
		case rhi::TextureType::TexCubeArray: return "cubearray";
	}
	return "2d";
}

const char* FormatLabel(rhi::Format fmt) {
	switch (fmt) {
		case rhi::Format::RGB8_UNORM:  return "rgb8";
		case rhi::Format::RGBA8_UNORM: return "rgba8";
		case rhi::Format::RG16F:       return "rg16f";
		case rhi::Format::RGB16F:      return "rgb16f";
		case rhi::Format::RGBA16F:     return "rgba16f";
		case rhi::Format::RGBA32F:     return "rgba32f";
		case rhi::Format::D24_UNORM:   return "d24";
		case rhi::Format::D32F:        return "d32f";
		default:                       return "unknown";
	}
}

bool IsDepthPreviewFormat(rhi::Format fmt) {
	return fmt == rhi::Format::D24_UNORM || fmt == rhi::Format::D32F;
}

} // namespace

void Editor::DrawRenderGraphContent(const rg::RenderGraph& graph, rg::RGDebugPreviewState& previewState) {
	ImGui::PushID("RenderGraph");

	ImGui::Text("passes: %u executed / %u total (%u culled)  |  transient pool: %u",
		graph.GetExecutedPassCount(),
		graph.GetTotalPassCount(),
		graph.GetCulledPassCount(),
		graph.GetTransientPoolSize());

	if (ImGui::Button("dump dag & sync2 barriers to log", ImVec2(-FLT_MIN, 0.0f))) {
		previewState.dumpGraphNextFrame = true;
	}

	ImGui::SeparatorText("rendergraph debug preview");
	const auto& debugTextures = graph.GetDebugTextures();
	const rg::RGDebugTextureInfo* activeInfo = nullptr;
	for (const auto& info : debugTextures) {
		if (info.name == previewState.selectedTextureName) {
			activeInfo = &info;
			break;
		}
	}

	const std::string comboPreview = previewState.selectedTextureName.empty()
		? "none (main output)"
		: ToLowerCopy(previewState.selectedTextureName);

	if (ImGui::BeginCombo("intermediate texture", comboPreview.c_str())) {
		if (ImGui::Selectable("none (main output)", previewState.selectedTextureName.empty())) {
			previewState.selectedTextureName.clear();
		}
		for (const auto& info : debugTextures) {
			const std::string lowerTex = ToLowerCopy(info.name);
			char itemLabel[256];
			if (info.depthOrLayers > 1) {
				snprintf(itemLabel, sizeof(itemLabel), "%s  [%s %s %ux%ux%u%s]",
					lowerTex.c_str(), TextureTypeLabel(info.type), FormatLabel(info.format),
					info.width, info.height, info.depthOrLayers, info.imported ? " imported" : "");
			} else {
				snprintf(itemLabel, sizeof(itemLabel), "%s  [%s %s %ux%u%s]",
					lowerTex.c_str(), TextureTypeLabel(info.type), FormatLabel(info.format),
					info.width, info.height, info.imported ? " imported" : "");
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
		ImGui::Checkbox("fullscreen preview", &previewState.fullscreen);
		if (!previewState.fullscreen) {
			ImGui::SameLine();
			ImGui::SetNextItemWidth(160.0f);
			ImGui::SliderFloat("pip size", &previewState.pipScale, 0.20f, 0.75f, "%.2f");
		}

		if (activeInfo) {
			const int maxSlices = (activeInfo->type == rhi::TextureType::TexCubeArray)
				? std::max(static_cast<int>(activeInfo->depthOrLayers) / 6, 1)
				: std::max(static_cast<int>(activeInfo->depthOrLayers), 1);
			if (maxSlices > 1) {
				ImGui::SliderInt("layer / slice", &previewState.layerOrSlice, 0, maxSlices - 1);
			}
			if (activeInfo->type == rhi::TextureType::TexCube || activeInfo->type == rhi::TextureType::TexCubeArray) {
				ImGui::Combo("cubemap face", &previewState.cubeFace, "+x\0-x\0+y\0-y\0+z\0-z\0");
			}
			if (activeInfo->mipLevels > 1) {
				ImGui::SliderInt("mip level", &previewState.mipLevel, 0, static_cast<int>(activeInfo->mipLevels) - 1);
			}

			if (IsDepthPreviewFormat(activeInfo->format)) {
				ImGui::Checkbox("contrast-stretch depth", &previewState.remapDepth);
				if (previewState.remapDepth) {
					ImGui::SliderFloat("depth contrast", &previewState.depthPower, 1.0f, 256.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
				}
			} else {
				ImGui::Combo("channels", &previewState.channelMode, "auto\0red\0green\0blue\0alpha\0");
				ImGui::Checkbox("hdr reinhard preview", &previewState.tonemapHDR);
				ImGui::SliderFloat("preview exposure", &previewState.exposure, -8.0f, 8.0f, "%.2f ev");
			}
		}
	}

	if (ImGui::TreeNode("compiled pass dag & derived sync2 barriers")) {
		const auto& passStats = graph.GetPassStats();
		for (size_t i = 0; i < passStats.size(); ++i) {
			const rg::RGPassStats& ps = passStats[i];
			const std::string lowerPass = ToLowerCopy(ps.name);
			if (ps.culled) {
				ImGui::TextDisabled("[culled] %s", lowerPass.c_str());
			} else {
				ImGui::BulletText("%s (%zu barriers)", lowerPass.c_str(), ps.barriers.size());
				if (!ps.barriers.empty() && ImGui::IsItemHovered()) {
					ImGui::BeginTooltip();
					for (const std::string& b : ps.barriers) {
						const std::string lowerBarrier = ToLowerCopy(b);
						ImGui::TextUnformatted(lowerBarrier.c_str());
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
	if (!ImGui::CollapsingHeader("rendergraph")) return;
	DrawRenderGraphContent(graph, previewState);
}
