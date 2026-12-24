/**************************************************************************/
/*  frame_generation_vulkan.cpp                                           */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "frame_generation_vulkan.h"

#ifdef WINDOWS_ENABLED

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

#include "thirdparty/amd-ffx-api/api/include/ffx_api.h"
#include "thirdparty/amd-ffx-api/framegeneration/include/ffx_framegeneration.h"
#include "thirdparty/amd-ffx-api/framegeneration/include/vk/ffx_api_framegeneration_vk.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct FrameGenerationVulkan::Library {
	PfnFfxCreateContext create_context = nullptr;
	PfnFfxDestroyContext destroy_context = nullptr;
	PfnFfxConfigure configure = nullptr;
	PfnFfxQuery query = nullptr;
	PfnFfxDispatch dispatch = nullptr;

	VkDeviceContext device = {};
	uint64_t generation_version = 0;
	uint64_t swap_chain_version = 0;
	String generation_version_name;

	ffxQueryDescSwapchainReplacementFunctionsVK swap_chain = {};
};

namespace {

// The version that was picked for this engine: it runs on every brand. The same DLL has an AI version (4.x) that only
// runs on some AMD cards.
constexpr const char *GENERATION_VERSION = "3.1.6";
constexpr const char *SWAP_CHAIN_VERSION = "3.1.";

void frame_generation_message(uint32_t p_type, const wchar_t *p_message) {
	const String text = "Frame generation: " + String::utf16((const char16_t *)p_message);
	if (p_type == FFX_API_MESSAGE_TYPE_ERROR) {
		ERR_PRINT(text);
	} else {
		WARN_PRINT(text);
	}
}

uint32_t to_ffx_format(VkFormat p_format) {
	switch (p_format) {
		case VK_FORMAT_B8G8R8A8_UNORM:
			return FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM;
		case VK_FORMAT_R8G8B8A8_UNORM:
			return FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
		default:
			return FFX_API_SURFACE_FORMAT_UNKNOWN;
	}
}

FfxApiResource make_resource(uint64_t p_image, uint32_t p_format, const Size2i &p_size) {
	FfxApiResource resource = {};
	resource.resource = (void *)p_image;
	resource.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
	resource.description.format = p_format;
	resource.description.width = p_size.width;
	resource.description.height = p_size.height;
	resource.description.depth = 1;
	resource.description.mipCount = 1;
	resource.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
	resource.description.usage = FFX_API_RESOURCE_USAGE_READ_ONLY;
	resource.state = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
	return resource;
}

VkQueueInfoFFXAPI make_queue(const FrameGenerationVulkan::QueueSlot &p_slot) {
	VkQueueInfoFFXAPI info = {};
	info.queue = p_slot.queue;
	info.familyIndex = p_slot.family;
	return info;
}

void store(float *r_target, const Vector3 &p_vector) {
	r_target[0] = p_vector.x;
	r_target[1] = p_vector.y;
	r_target[2] = p_vector.z;
}

String file_beside_executable(const char *p_name) {
	return OS::get_singleton()->get_executable_path().get_base_dir().path_join(p_name);
}

constexpr const char *LOADER_FILE = "amd_fidelityfx_loader_vk.dll";
constexpr const char *GENERATION_FILE = "amd_fidelityfx_framegeneration_vk.dll";

} // namespace

bool FrameGenerationVulkan::has_files() {
	return FileAccess::exists(file_beside_executable(LOADER_FILE)) && FileAccess::exists(file_beside_executable(GENERATION_FILE));
}

String FrameGenerationVulkan::load(VkPhysicalDevice p_physical_device, VkDevice p_device, void *p_get_device_proc_addr) {
	device = p_device;
	physical_device = p_physical_device;

	void *handle = nullptr;
	if (OS::get_singleton()->open_dynamic_library(file_beside_executable(LOADER_FILE), handle) != OK || handle == nullptr) {
		return "AMD's loader DLL could not be opened";
	}
	void *symbols[5] = {};
	const char *names[5] = { "ffxCreateContext", "ffxDestroyContext", "ffxConfigure", "ffxQuery", "ffxDispatch" };
	for (int i = 0; i < 5; i++) {
		if (OS::get_singleton()->get_dynamic_library_symbol_handle(handle, names[i], symbols[i]) != OK || symbols[i] == nullptr) {
			return vformat("%s is missing from AMD's loader DLL", names[i]);
		}
	}

	library = memnew(Library);
	library->create_context = (PfnFfxCreateContext)symbols[0];
	library->destroy_context = (PfnFfxDestroyContext)symbols[1];
	library->configure = (PfnFfxConfigure)symbols[2];
	library->query = (PfnFfxQuery)symbols[3];
	library->dispatch = (PfnFfxDispatch)symbols[4];
	library->device.vkDevice = p_device;
	library->device.vkPhysicalDevice = p_physical_device;
	library->device.vkDeviceProcAddr = (PFN_vkGetDeviceProcAddr)p_get_device_proc_addr;

	// Finds the id of the version that begins with a name. Leaves the names it saw in r_offered.
	auto find_version = [&](uint64_t p_type, const char *p_wanted, uint64_t &r_id, String &r_name, String &r_offered) {
		uint64_t count = 0;
		ffxQueryDescGetVersions versions = {};
		versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
		versions.createDescType = p_type;
		versions.device = &library->device;
		versions.outputCount = &count;
		if (library->query(nullptr, &versions.header) != FFX_API_RETURN_OK || count == 0) {
			return false;
		}
		LocalVector<uint64_t> ids;
		LocalVector<const char *> version_names;
		ids.resize(count);
		version_names.resize(count);
		versions.versionIds = ids.ptr();
		versions.versionNames = version_names.ptr();
		if (library->query(nullptr, &versions.header) != FFX_API_RETURN_OK) {
			return false;
		}
		bool found = false;
		for (uint64_t i = 0; i < count; i++) {
			const String name = String::utf8(version_names[i]);
			r_offered += (i > 0 ? ", " : "") + name;
			if (!found && name.begins_with(p_wanted)) {
				r_id = ids[i];
				r_name = name;
				found = true;
			}
		}
		return found;
	};

	String offered;
	if (!find_version(FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, GENERATION_VERSION, library->generation_version, library->generation_version_name, offered)) {
		return vformat("AMD's DLL does not offer version %s, only: %s", GENERATION_VERSION, offered.is_empty() ? String("none") : offered);
	}
	String swap_chain_offered;
	String swap_chain_name;
	if (!find_version(FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK, SWAP_CHAIN_VERSION, library->swap_chain_version, swap_chain_name, swap_chain_offered)) {
		return vformat("AMD's DLL does not offer swap chain %sx, only: %s", SWAP_CHAIN_VERSION, swap_chain_offered.is_empty() ? String("none") : swap_chain_offered);
	}
	print_line(vformat("Frame generation: AMD FSR %s, swap chain %s (offered: %s; swap chains: %s).", library->generation_version_name, swap_chain_name, offered, swap_chain_offered));
	return String();
}

// AMD's Vulkan swap chain creates its events with fixed names, so Windows hands the same events to every program of the
// user that runs it. Two of them take each other's signals, and both freeze. Only one program at a time may run it.
bool FrameGenerationVulkan::_claim_program() {
	// Settles which of two copies of this engine was first.
	program_mutex = (void *)CreateMutexW(nullptr, FALSE, L"Local\\GodotFrameGenerationVulkan");
	bool taken = program_mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS;
	// One of AMD's events, for all other programs. ERROR_ACCESS_DENIED also means that it is there.
	const HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, L"InterpolationEvent");
	if (event != nullptr) {
		CloseHandle(event);
		taken = true;
	} else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
		taken = true;
	}
	if (taken) {
		_release_program();
	}
	return !taken;
}

void FrameGenerationVulkan::_release_program() {
	if (program_mutex != nullptr) {
		CloseHandle((HANDLE)program_mutex);
		program_mutex = nullptr;
	}
}

VkResult FrameGenerationVulkan::create_swap_chain(const VkSwapchainCreateInfoKHR &p_create_info, const Queues &p_queues, VkSwapchainKHR &r_swap_chain) {
	ERR_FAIL_NULL_V(library, VK_ERROR_INITIALIZATION_FAILED);
	ERR_FAIL_COND_V(is_active(), VK_ERROR_INITIALIZATION_FAILED);
	start_problem = "AMD's swap chain could not start";
	if (to_ffx_format(p_create_info.imageFormat) == FFX_API_SURFACE_FORMAT_UNKNOWN) {
		return VK_ERROR_FORMAT_NOT_SUPPORTED;
	}
	if (!_claim_program()) {
		start_problem = "another running program uses AMD's frame generation, close it and restart";
		WARN_PRINT("Frame generation: off, because " + start_problem + ".");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	ffxOverrideVersion version_desc = {};
	version_desc.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	version_desc.versionId = library->swap_chain_version;

	ffxCreateContextDescFrameGenerationSwapChainVersionVK header_desc = {};
	header_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
	header_desc.header.pNext = &version_desc.header;
	header_desc.version = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;

	VkSwapchainKHR created = VK_NULL_HANDLE;
	ffxCreateContextDescFrameGenerationSwapChainVK desc = {};
	desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
	desc.header.pNext = &header_desc.header;
	desc.physicalDevice = physical_device;
	desc.device = device;
	desc.swapchain = &created;
	desc.createInfo = p_create_info;
	desc.gameQueue = make_queue(p_queues.game);
	desc.asyncComputeQueue = make_queue(p_queues.async_compute);
	desc.presentQueue = make_queue(p_queues.present);
	desc.imageAcquireQueue = make_queue(p_queues.acquire);

	ffxContext context = nullptr;
	ffxReturnCode_t result = library->create_context(&context, &desc.header, nullptr);
	if (result != FFX_API_RETURN_OK || context == nullptr || created == VK_NULL_HANDLE) {
		ERR_PRINT(vformat("Frame generation: AMD's swap chain could not start (code %d).", result));
		_release_program();
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	library->swap_chain = {};
	library->swap_chain.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
	result = library->query(&context, &library->swap_chain.header);
	if (result != FFX_API_RETURN_OK || library->swap_chain.pOutDestroySwapchainFFXAPI == nullptr) {
		// Nothing can free the swap chain without these, and it holds the window.
		library->destroy_context(&context, nullptr);
		ERR_PRINT(vformat("Frame generation: AMD's swap chain gave no functions (code %d).", result));
		_release_program();
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	swap_chain_context = context;
	swap_chain = created;
	swap_chain_format = p_create_info.imageFormat;
	swap_chain_size = p_create_info.imageExtent;
	generating = false;
	prepared = false;
	r_swap_chain = created;
	return VK_SUCCESS;
}

void FrameGenerationVulkan::destroy_swap_chain() {
	if (!is_active()) {
		return;
	}
	_destroy_generation_context();
	ffxContext context = swap_chain_context;
	library->destroy_context(&context, nullptr);
	library->swap_chain.pOutDestroySwapchainFFXAPI(device, swap_chain, nullptr, (void *)swap_chain);
	swap_chain_context = nullptr;
	swap_chain = VK_NULL_HANDLE;
	prepared = false;
	_release_program();
}

VkResult FrameGenerationVulkan::get_images(uint32_t *r_count, VkImage *r_images) const {
	return library->swap_chain.pOutGetSwapchainImagesKHR(device, swap_chain, r_count, r_images);
}

VkResult FrameGenerationVulkan::acquire(VkSemaphore p_semaphore, uint32_t *r_index) const {
	return library->swap_chain.pOutAcquireNextImageKHR(device, swap_chain, UINT64_MAX, p_semaphore, VK_NULL_HANDLE, r_index);
}

VkResult FrameGenerationVulkan::present(VkQueue p_queue, const VkPresentInfoKHR *p_info) const {
	return library->swap_chain.pOutQueuePresentKHR(p_queue, p_info);
}

uint64_t FrameGenerationVulkan::get_present_count() const {
	return is_active() ? library->swap_chain.pOutGetLastPresentCountFFXAPI(swap_chain) : 0;
}

void FrameGenerationVulkan::_create_generation_context(const RenderingDeviceDriver::FrameGenerationInput &p_input, uint32_t p_world_format) {
	ffxOverrideVersion version_desc = {};
	version_desc.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	version_desc.versionId = library->generation_version;

	ffxCreateContextDescFrameGenerationVersion header_desc = {};
	header_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
	header_desc.header.pNext = &version_desc.header;
	header_desc.version = FFX_FRAMEGENERATION_VERSION;

	ffxCreateContextDescFrameGenerationHudless world_desc = {};
	world_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
	world_desc.header.pNext = &header_desc.header;
	world_desc.hudlessBackBufferFormat = p_world_format;

	ffxCreateBackendVKDesc backend_desc = {};
	backend_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
	backend_desc.header.pNext = &world_desc.header;
	backend_desc.deviceContext = library->device;

	// The render size may change up to the size of the window without a new context.
	max_render_size = p_input.render_size.max(p_input.display_size);
	world_format = p_world_format;

	ffxCreateContextDescFrameGeneration desc = {};
	desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
	desc.header.pNext = &backend_desc.header;
	desc.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
	if (int(GLOBAL_GET("rendering/frame_generation/debug_view")) > 0) {
		desc.flags |= FFX_FRAMEGENERATION_ENABLE_DEBUG_CHECKING;
	}
	desc.displaySize = { swap_chain_size.width, swap_chain_size.height };
	desc.maxRenderSize = { uint32_t(max_render_size.width), uint32_t(max_render_size.height) };
	desc.backBufferFormat = to_ffx_format(swap_chain_format);

	ffxContext context = nullptr;
	const ffxReturnCode_t result = library->create_context(&context, &desc.header, nullptr);
	if (result != FFX_API_RETURN_OK || context == nullptr) {
		ERR_PRINT(vformat("Frame generation: AMD's library could not start (code %d). It is switched off.", result));
		failed = true;
		return;
	}
	generation_context = context;

	ffxConfigureDescGlobalDebug debug_desc = {};
	debug_desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG;
	debug_desc.effectId = FFX_API_EFFECT_ID_FRAMEGENERATION;
	debug_desc.fpMessage = frame_generation_message;
	debug_desc.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
	library->configure(&context, &debug_desc.header);

	ffxQueryGetProviderVersion provider = {};
	provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	String running = "unknown";
	if (library->query(&context, &provider.header) == FFX_API_RETURN_OK && provider.versionName != nullptr) {
		running = String::utf8(provider.versionName);
	}
	print_line(vformat("Frame generation: running AMD FSR %s, %dx%d world in a %dx%d window.", running,
			p_input.render_size.width, p_input.render_size.height, swap_chain_size.width, swap_chain_size.height));
}

void FrameGenerationVulkan::_destroy_generation_context() {
	if (generation_context == nullptr) {
		return;
	}
	// Switching it off waits until AMD's swap chain has shown everything and the queues are empty.
	if (generating) {
		_configure(false, nullptr);
	}
	vkDeviceWaitIdle(device);
	ffxContext context = generation_context;
	library->destroy_context(&context, nullptr);
	generation_context = nullptr;
}

bool FrameGenerationVulkan::_configure(bool p_enabled, const RenderingDeviceDriver::FrameGenerationInput *p_input) {
	ffxConfigureDescFrameGeneration desc = {};
	desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
	desc.swapChain = (void *)swap_chain;
	desc.frameGenerationEnabled = p_enabled;
	desc.frameID = frame_id;
	desc.generationRect = { 0, 0, int32_t(swap_chain_size.width), int32_t(swap_chain_size.height) };
	if (p_enabled) {
		desc.frameGenerationCallback = [](ffxDispatchDescFrameGeneration *p_desc, void *p_self) -> ffxReturnCode_t {
			FrameGenerationVulkan *self = (FrameGenerationVulkan *)p_self;
			ffxContext context = self->generation_context;
			return self->library->dispatch(&context, &p_desc->header);
		};
		desc.frameGenerationCallbackUserContext = this;
		// The interface is found by comparing this picture with the finished one, and is copied over sharp.
		desc.HUDLessColor = make_resource(p_input->world, world_format, p_input->display_size);
		switch (int(GLOBAL_GET_CACHED(int, "rendering/frame_generation/debug_view"))) {
			case 1:
				desc.flags = FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES | FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_RESET_INDICATORS;
				break;
			case 2:
				desc.flags = FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW;
				break;
			case 3:
				desc.onlyPresentGenerated = true;
				break;
			default:
				break;
		}
	}
	ffxContext context = generation_context;
	const ffxReturnCode_t result = library->configure(&context, &desc.header);
	if (result != FFX_API_RETURN_OK) {
		ERR_PRINT_ONCE(vformat("Frame generation: AMD's library refused its settings (code %d).", result));
		failed = failed || p_enabled;
		return false;
	}
	generating = p_enabled;
	return true;
}

void FrameGenerationVulkan::prepare(VkCommandBuffer p_command_buffer, const RenderingDeviceDriver::FrameGenerationInput &p_input) {
	if (!is_active() || prepared) {
		return;
	}
	// While the window changes size, one frame can still have the old size.
	if (p_input.display_size != Size2i(swap_chain_size.width, swap_chain_size.height)) {
		return;
	}
	const uint32_t format = p_input.world_format == RenderingDeviceCommons::DATA_FORMAT_R8G8B8A8_UNORM ? FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM : FFX_API_SURFACE_FORMAT_UNKNOWN;
	if (format == FFX_API_SURFACE_FORMAT_UNKNOWN) {
		return;
	}
	if (generation_context != nullptr && (p_input.render_size.width > max_render_size.width || p_input.render_size.height > max_render_size.height)) {
		_destroy_generation_context();
	}
	if (generation_context == nullptr) {
		_create_generation_context(p_input, format);
		if (generation_context == nullptr) {
			return;
		}
	}

	// AMD starts over when this number does not go up by exactly one.
	frame_id++;
	if (!_configure(true, &p_input)) {
		return;
	}

	ffxDispatchDescFrameGenerationPrepareV2 desc = {};
	desc.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
	desc.frameID = frame_id;
	desc.commandList = (void *)p_command_buffer;
	desc.renderSize = { uint32_t(p_input.render_size.width), uint32_t(p_input.render_size.height) };
	desc.jitterOffset = { float(p_input.jitter.x), float(p_input.jitter.y) };
	desc.motionVectorScale = { float(p_input.render_size.width), float(p_input.render_size.height) };
	desc.frameTimeDelta = p_input.delta_time * 1000.0f; // AMD wants milliseconds.
	desc.reset = p_input.reset;
	desc.cameraNear = p_input.z_near;
	desc.cameraFar = p_input.z_far;
	desc.cameraFovAngleVertical = p_input.fovy;
	desc.viewSpaceToMetersFactor = 1.0f;
	desc.depth = make_resource(p_input.depth, FFX_API_SURFACE_FORMAT_R32_FLOAT, p_input.render_size);
	desc.motionVectors = make_resource(p_input.velocity, FFX_API_SURFACE_FORMAT_R16G16_FLOAT, p_input.render_size);
	store(desc.cameraPosition, p_input.camera.origin);
	store(desc.cameraUp, p_input.camera.basis.get_column(1));
	store(desc.cameraRight, p_input.camera.basis.get_column(0));
	store(desc.cameraForward, -p_input.camera.basis.get_column(2));

	ffxContext context = generation_context;
	const ffxReturnCode_t result = library->dispatch(&context, &desc.header);
	if (result != FFX_API_RETURN_OK) {
		ERR_PRINT_ONCE(vformat("Frame generation: a frame could not be prepared (code %d).", result));
		failed = true;
		return;
	}
	prepared = true;
}

void FrameGenerationVulkan::finish_frame() {
	if (!prepared && generating) {
		_configure(false, nullptr);
	}
	prepared = false;
}

FrameGenerationVulkan::~FrameGenerationVulkan() {
	if (library != nullptr) {
		destroy_swap_chain();
		memdelete(library);
	}
}

#else

struct FrameGenerationVulkan::Library {};

bool FrameGenerationVulkan::has_files() {
	return false;
}

String FrameGenerationVulkan::load(VkPhysicalDevice p_physical_device, VkDevice p_device, void *p_get_device_proc_addr) {
	return "Windows only";
}

VkResult FrameGenerationVulkan::create_swap_chain(const VkSwapchainCreateInfoKHR &p_create_info, const Queues &p_queues, VkSwapchainKHR &r_swap_chain) {
	return VK_ERROR_INITIALIZATION_FAILED;
}

void FrameGenerationVulkan::destroy_swap_chain() {}

VkResult FrameGenerationVulkan::get_images(uint32_t *r_count, VkImage *r_images) const {
	return VK_ERROR_INITIALIZATION_FAILED;
}

VkResult FrameGenerationVulkan::acquire(VkSemaphore p_semaphore, uint32_t *r_index) const {
	return VK_ERROR_INITIALIZATION_FAILED;
}

void FrameGenerationVulkan::finish_frame() {}

VkResult FrameGenerationVulkan::present(VkQueue p_queue, const VkPresentInfoKHR *p_info) const {
	return VK_ERROR_INITIALIZATION_FAILED;
}

uint64_t FrameGenerationVulkan::get_present_count() const {
	return 0;
}

void FrameGenerationVulkan::prepare(VkCommandBuffer p_command_buffer, const RenderingDeviceDriver::FrameGenerationInput &p_input) {}

FrameGenerationVulkan::~FrameGenerationVulkan() {}

#endif // WINDOWS_ENABLED
