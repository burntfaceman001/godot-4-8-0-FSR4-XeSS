// dlss_bridge.dll: NVIDIA's DLSS SDK behind plain C functions. See dlss_bridge.h (thirdparty/dlss_bridge in the engine).

#include <vulkan/vulkan.h>

#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>

#include "dlss_bridge.h"

namespace {

// NVIDIA asks engines without a number from them for an id of their own in this form.
constexpr const char *PROJECT_ID = "6d1f0c52-7a3e-4b0b-9c55-2f8e41d7a9b3";
constexpr uint32_t MAX_EXTENSIONS = 32;

wchar_t data_path[1024];
wchar_t library_path[1024];
char engine_version[64];
const wchar_t *library_paths[1] = { library_path };
const char *instance_names[MAX_EXTENSIONS];
const char *device_names[MAX_EXTENSIONS];

VkDevice device = nullptr;
NVSDK_NGX_Parameter *parameters = nullptr;

template <typename To, typename From>
void copy_text(To *r_to, const From *p_from, uint32_t p_size) {
	uint32_t i = 0;
	for (; p_from[i] != 0 && i + 1 < p_size; i++) {
		r_to[i] = To(p_from[i]);
	}
	r_to[i] = 0;
}

NVSDK_NGX_FeatureCommonInfo common_info() {
	NVSDK_NGX_FeatureCommonInfo info = {};
	info.PathListInfo.Path = library_paths;
	info.PathListInfo.Length = 1;
	return info;
}

NVSDK_NGX_FeatureDiscoveryInfo discovery_info(const NVSDK_NGX_FeatureCommonInfo *p_common) {
	NVSDK_NGX_FeatureDiscoveryInfo info = {};
	info.SDKVersion = NVSDK_NGX_Version_API;
	info.FeatureID = NVSDK_NGX_Feature_SuperSampling;
	info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
	info.Identifier.v.ProjectDesc.ProjectId = PROJECT_ID;
	info.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
	info.Identifier.v.ProjectDesc.EngineVersion = engine_version;
	info.ApplicationDataPath = data_path;
	info.FeatureInfo = p_common;
	return info;
}

uint32_t give_names(uint32_t p_result, uint32_t p_count, const VkExtensionProperties *p_properties, const char **r_buffer, uint32_t *r_count, const char *const **r_names) {
	*r_count = 0;
	*r_names = r_buffer;
	if (NVSDK_NGX_FAILED(p_result)) {
		return p_result;
	}
	if (p_count > MAX_EXTENSIONS || (p_count > 0 && p_properties == nullptr)) {
		return NVSDK_NGX_Result_Fail;
	}
	for (uint32_t i = 0; i < p_count; i++) {
		r_buffer[i] = p_properties[i].extensionName;
	}
	*r_count = p_count;
	return p_result;
}

uint32_t bridge_version() {
	return DLSS_BRIDGE_VERSION;
}

void bridge_setup(const uint16_t *p_data_path, const uint16_t *p_library_path, const char *p_engine_version) {
	copy_text(data_path, p_data_path, 1024);
	copy_text(library_path, p_library_path, 1024);
	copy_text(engine_version, p_engine_version, 64);
}

uint32_t bridge_instance_extensions(uint32_t *r_count, const char *const **r_names) {
	const NVSDK_NGX_FeatureCommonInfo common = common_info();
	const NVSDK_NGX_FeatureDiscoveryInfo info = discovery_info(&common);
	uint32_t count = 0;
	VkExtensionProperties *properties = nullptr;
	const NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&info, &count, &properties);
	return give_names(result, count, properties, instance_names, r_count, r_names);
}

uint32_t bridge_device_extensions(void *p_instance, void *p_physical_device, uint32_t *r_count, const char *const **r_names) {
	const NVSDK_NGX_FeatureCommonInfo common = common_info();
	const NVSDK_NGX_FeatureDiscoveryInfo info = discovery_info(&common);
	uint32_t count = 0;
	VkExtensionProperties *properties = nullptr;
	const NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements((VkInstance)p_instance, (VkPhysicalDevice)p_physical_device, &info, &count, &properties);
	return give_names(result, count, properties, device_names, r_count, r_names);
}

void bridge_stop() {
	if (parameters != nullptr) {
		NVSDK_NGX_VULKAN_DestroyParameters(parameters);
		parameters = nullptr;
	}
	if (device != nullptr) {
		NVSDK_NGX_VULKAN_Shutdown1(device);
		device = nullptr;
	}
}

uint32_t bridge_start(void *p_instance, void *p_physical_device, void *p_device, void *p_get_instance_proc_addr, void *p_get_device_proc_addr, DlssBridgeSupport *r_support) {
	*r_support = {};
	const NVSDK_NGX_FeatureCommonInfo common = common_info();
	NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_Init_with_ProjectID(PROJECT_ID, NVSDK_NGX_ENGINE_TYPE_CUSTOM, engine_version, data_path,
			(VkInstance)p_instance, (VkPhysicalDevice)p_physical_device, (VkDevice)p_device,
			(PFN_vkGetInstanceProcAddr)p_get_instance_proc_addr, (PFN_vkGetDeviceProcAddr)p_get_device_proc_addr, &common);
	if (NVSDK_NGX_FAILED(result)) {
		return result;
	}
	device = (VkDevice)p_device;
	result = NVSDK_NGX_VULKAN_GetCapabilityParameters(&parameters);
	if (NVSDK_NGX_FAILED(result)) {
		parameters = nullptr;
		bridge_stop();
		return result;
	}
	NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSampling_Available, &r_support->available);
	NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &r_support->needs_new_driver);
	NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &r_support->min_driver_major);
	NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &r_support->min_driver_minor);
	NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &r_support->init_result);
	return result;
}

// The modes differ in the render sizes they take. The first one that takes ours, best quality first.
NVSDK_NGX_PerfQuality_Value pick_quality(uint32_t p_render_width, uint32_t p_render_height, uint32_t p_output_width, uint32_t p_output_height) {
	if (p_render_width >= p_output_width && p_render_height >= p_output_height) {
		return NVSDK_NGX_PerfQuality_Value_DLAA;
	}
	const NVSDK_NGX_PerfQuality_Value modes[] = {
		NVSDK_NGX_PerfQuality_Value_MaxQuality,
		NVSDK_NGX_PerfQuality_Value_Balanced,
		NVSDK_NGX_PerfQuality_Value_MaxPerf,
		NVSDK_NGX_PerfQuality_Value_UltraPerformance,
	};
	NVSDK_NGX_PerfQuality_Value nearest = NVSDK_NGX_PerfQuality_Value_MaxQuality;
	uint32_t nearest_distance = UINT32_MAX;
	for (const NVSDK_NGX_PerfQuality_Value mode : modes) {
		unsigned int width = 0, height = 0, max_width = 0, max_height = 0, min_width = 0, min_height = 0;
		float sharpness = 0.0f;
		const NVSDK_NGX_Result result = NGX_DLSS_GET_OPTIMAL_SETTINGS(parameters, p_output_width, p_output_height, mode, &width, &height, &max_width, &max_height, &min_width, &min_height, &sharpness);
		if (NVSDK_NGX_FAILED(result) || width == 0) {
			continue;
		}
		if (p_render_width >= min_width && p_render_width <= max_width && p_render_height >= min_height && p_render_height <= max_height) {
			return mode;
		}
		const uint32_t distance = width > p_render_width ? width - p_render_width : p_render_width - width;
		if (distance < nearest_distance) {
			nearest_distance = distance;
			nearest = mode;
		}
	}
	return nearest;
}

uint32_t bridge_create(void *p_command_buffer, uint32_t p_render_width, uint32_t p_render_height, uint32_t p_output_width, uint32_t p_output_height, void **r_feature, int32_t *r_quality) {
	*r_feature = nullptr;
	if (parameters == nullptr) {
		return NVSDK_NGX_Result_FAIL_NotInitialized;
	}
	NVSDK_NGX_DLSS_Create_Params create = {};
	create.Feature.InWidth = p_render_width;
	create.Feature.InHeight = p_render_height;
	create.Feature.InTargetWidth = p_output_width;
	create.Feature.InTargetHeight = p_output_height;
	create.Feature.InPerfQualityValue = pick_quality(p_render_width, p_render_height, p_output_width, p_output_height);
	create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
			NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
	*r_quality = create.Feature.InPerfQualityValue;
	NVSDK_NGX_Handle *handle = nullptr;
	const NVSDK_NGX_Result result = NGX_VULKAN_CREATE_DLSS_EXT1(device, (VkCommandBuffer)p_command_buffer, 1, 1, &handle, parameters, &create);
	if (!NVSDK_NGX_FAILED(result)) {
		*r_feature = handle;
	}
	return result;
}

NVSDK_NGX_Resource_VK resource(const DlssBridgeImage &p_image, bool p_write) {
	const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	return NVSDK_NGX_Create_ImageView_Resource_VK((VkImageView)p_image.view, (VkImage)p_image.image, range, VkFormat(p_image.format), p_image.width, p_image.height, p_write);
}

uint32_t bridge_evaluate(void *p_command_buffer, void *p_feature, const DlssBridgeEvaluate *p_params) {
	if (parameters == nullptr || p_feature == nullptr) {
		return NVSDK_NGX_Result_FAIL_NotInitialized;
	}
	NVSDK_NGX_Resource_VK color = resource(p_params->color, false);
	NVSDK_NGX_Resource_VK depth = resource(p_params->depth, false);
	NVSDK_NGX_Resource_VK velocity = resource(p_params->velocity, false);
	NVSDK_NGX_Resource_VK output = resource(p_params->output, true);
	NVSDK_NGX_VK_DLSS_Eval_Params eval = {};
	eval.Feature.pInColor = &color;
	eval.Feature.pInOutput = &output;
	eval.pInDepth = &depth;
	eval.pInMotionVectors = &velocity;
	eval.InJitterOffsetX = p_params->jitter_x;
	eval.InJitterOffsetY = p_params->jitter_y;
	eval.InMVScaleX = p_params->velocity_scale_x;
	eval.InMVScaleY = p_params->velocity_scale_y;
	eval.InRenderSubrectDimensions.Width = p_params->color.width;
	eval.InRenderSubrectDimensions.Height = p_params->color.height;
	eval.InFrameTimeDeltaInMsec = p_params->frame_time_ms;
	eval.InReset = p_params->reset != 0 ? 1 : 0;
	return NGX_VULKAN_EVALUATE_DLSS_EXT((VkCommandBuffer)p_command_buffer, (NVSDK_NGX_Handle *)p_feature, parameters, &eval);
}

uint32_t bridge_release(void *p_feature) {
	return NVSDK_NGX_VULKAN_ReleaseFeature((NVSDK_NGX_Handle *)p_feature);
}

} // namespace

extern "C" __declspec(dllexport) void dlss_bridge_get_functions(DlssBridgeFunctions *r_functions) {
	*r_functions = {
		bridge_version,
		bridge_setup,
		bridge_instance_extensions,
		bridge_device_extensions,
		bridge_start,
		bridge_create,
		bridge_evaluate,
		bridge_release,
		bridge_stop,
	};
}
