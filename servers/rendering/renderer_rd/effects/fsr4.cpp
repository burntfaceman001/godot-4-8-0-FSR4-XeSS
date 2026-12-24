/**************************************************************************/
/*  fsr4.cpp                                                               */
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

#include "fsr4.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#ifdef WINDOWS_ENABLED
#include "thirdparty/amd-ffx-api/upscalers/include/ffx_upscale.h"
#endif

using namespace RendererRD;

#ifdef WINDOWS_ENABLED

namespace {

// These two mirror api/include/vk/ffx_api_vk.h without needing the Vulkan headers here.
struct VkDeviceContextFFX {
	void *device = nullptr;
	void *physical_device = nullptr;
	void *get_device_proc_addr = nullptr;
};

struct CreateBackendVKDesc {
	ffxCreateContextDescHeader header;
	VkDeviceContextFFX device_context;
};

constexpr uint64_t CREATE_BACKEND_VK_TYPE = FFX_API_MAKE_BACKEND_SUB_ID(FFX_API_BACKEND_ID_VK, 0x03);

struct Library {
	PfnFfxCreateContext create_context = nullptr;
	PfnFfxDestroyContext destroy_context = nullptr;
	PfnFfxQuery query = nullptr;
	PfnFfxDispatch dispatch = nullptr;
	VkDeviceContextFFX device;
	LocalVector<uint64_t> version_ids;
	LocalVector<String> version_names;
} library;

void ffx_message(uint32_t p_type, const wchar_t *p_message) {
	const String text = "FSR 4: " + String::utf16((const char16_t *)p_message);
	if (p_type == FFX_API_MESSAGE_TYPE_ERROR) {
		ERR_PRINT(text);
	} else {
		WARN_PRINT(text);
	}
}

FfxApiResource make_resource(uint64_t p_image, uint32_t p_format, const Size2i &p_size, uint32_t p_usage, uint32_t p_state) {
	FfxApiResource resource = {};
	resource.resource = (void *)p_image;
	resource.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
	resource.description.format = p_format;
	resource.description.width = p_size.width;
	resource.description.height = p_size.height;
	resource.description.depth = 1;
	resource.description.mipCount = 1;
	resource.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
	resource.description.usage = p_usage;
	resource.state = p_state;
	return resource;
}

// Index of the version to use: the project setting when it names one, else the first 4.x. -1 when there is none.
int find_version() {
	const String wanted = GLOBAL_GET("rendering/scaling_3d/fsr4_version");
	if (!wanted.is_empty()) {
		for (uint32_t i = 0; i < library.version_names.size(); i++) {
			if (library.version_names[i].containsn(wanted)) {
				return i;
			}
		}
		WARN_PRINT(vformat("FSR 4: version \"%s\" is not offered, using the newest 4.x.", wanted));
	}
	for (uint32_t i = 0; i < library.version_names.size(); i++) {
		if (library.version_names[i].begins_with("4.")) {
			return i;
		}
	}
	return -1;
}

} // namespace

void FSR4Effect::_load() {
	RenderingDeviceDriver *driver = RD::get_singleton()->get_device_driver();
	RenderingDeviceDriver::VulkanInterop interop;
	if (!driver->get_vulkan_interop(interop) || !interop.amd_card) {
		print_line("FSR 4: not available (needs an AMD graphics card and the Vulkan driver).");
		return;
	}
	const String path = OS::get_singleton()->get_executable_path().get_base_dir().path_join("amd_fidelityfx_loader_vk.dll");
	if (!FileAccess::exists(path)) {
		print_line(vformat("FSR 4: not available (%s not found).", path));
		return;
	}

	void *handle = nullptr;
	if (OS::get_singleton()->open_dynamic_library(path, handle) != OK || handle == nullptr) {
		print_line("FSR 4: not available (AMD's loader DLL could not be opened).");
		return;
	}
	void *symbols[4] = {};
	const char *names[4] = { "ffxCreateContext", "ffxDestroyContext", "ffxQuery", "ffxDispatch" };
	for (int i = 0; i < 4; i++) {
		if (OS::get_singleton()->get_dynamic_library_symbol_handle(handle, names[i], symbols[i]) != OK || symbols[i] == nullptr) {
			print_line(vformat("FSR 4: not available (%s is missing from AMD's loader DLL).", names[i]));
			return;
		}
	}
	library.create_context = (PfnFfxCreateContext)symbols[0];
	library.destroy_context = (PfnFfxDestroyContext)symbols[1];
	library.query = (PfnFfxQuery)symbols[2];
	library.dispatch = (PfnFfxDispatch)symbols[3];
	library.device.device = (void *)interop.device;
	library.device.physical_device = (void *)interop.physical_device;
	library.device.get_device_proc_addr = interop.get_device_proc_addr;

	uint64_t count = 0;
	ffxQueryDescGetVersions versions = {};
	versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
	versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	versions.device = &library.device;
	versions.outputCount = &count;
	ffxReturnCode_t result = library.query(nullptr, &versions.header);
	LocalVector<const char *> version_names;
	if (result == FFX_API_RETURN_OK && count > 0) {
		library.version_ids.resize(count);
		version_names.resize(count);
		for (const char *&name : version_names) {
			name = nullptr;
		}
		versions.versionIds = library.version_ids.ptr();
		versions.versionNames = version_names.ptr();
		result = library.query(nullptr, &versions.header);
	}
	String offered;
	if (result == FFX_API_RETURN_OK) {
		for (uint64_t i = 0; i < count; i++) {
			library.version_names.push_back(String::utf8(version_names[i]));
			offered += (i > 0 ? ", " : "") + library.version_names[i];
		}
	}
	const int version = find_version();
	available = version >= 0;
	print_line(vformat("FSR 4: %s. Versions offered: %s (query result %d). Vulkan features: %s.",
			available ? "available, using " + library.version_names[version] : String("not available"),
			offered.is_empty() ? String("none") : offered, result, interop.features));
	RenderingServer::set_fsr4_info(available, available ? library.version_names[version] : String());
}

FSR4Context *FSR4Effect::create_context(const Size2i &p_internal_size, const Size2i &p_target_size) {
	const int version = available ? find_version() : -1;
	if (version < 0) {
		return nullptr;
	}

	ffxOverrideVersion version_desc = {};
	version_desc.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	version_desc.versionId = library.version_ids[version];

	ffxCreateContextDescUpscaleVersion header_desc = {};
	header_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
	header_desc.header.pNext = &version_desc.header;
	header_desc.version = FFX_UPSCALER_VERSION;

	CreateBackendVKDesc backend_desc = {};
	backend_desc.header.type = CREATE_BACKEND_VK_TYPE;
	backend_desc.header.pNext = &header_desc.header;
	backend_desc.device_context = library.device;

	ffxCreateContextDescUpscale desc = {};
	desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	desc.header.pNext = &backend_desc.header;
	desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
	if (GLOBAL_GET("rendering/scaling_3d/fsr4_debug")) {
		desc.flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING | FFX_UPSCALE_ENABLE_DEBUG_VISUALIZATION;
	}
	desc.maxRenderSize = { uint32_t(p_internal_size.width), uint32_t(p_internal_size.height) };
	desc.maxUpscaleSize = { uint32_t(p_target_size.width), uint32_t(p_target_size.height) };
	desc.fpMessage = ffx_message;

	ffxContext ffx = nullptr;
	const ffxReturnCode_t result = library.create_context(&ffx, &desc.header, nullptr);
	if (result != FFX_API_RETURN_OK || ffx == nullptr) {
		ERR_PRINT(vformat("FSR 4: AMD's library could not start (code %d). Using FSR 2 instead.", result));
		available = false;
		RenderingServer::set_fsr4_info(false, String());
		return nullptr;
	}

	// Older versions live in the same DLL, so report the one that really runs.
	ffxQueryGetProviderVersion provider = {};
	provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	String running = "unknown";
	if (library.query(&ffx, &provider.header) == FFX_API_RETURN_OK && provider.versionName != nullptr) {
		running = String::utf8(provider.versionName);
	}
	RenderingServer::set_fsr4_info(true, running);
	print_line(vformat("FSR 4: running version %s, %dx%d to %dx%d.", running, p_internal_size.width, p_internal_size.height, p_target_size.width, p_target_size.height));

	FSR4Context *context = memnew(FSR4Context);
	context->owner = this;
	context->ffx = ffx;
	return context;
}

void FSR4Effect::collect_retired(bool p_all) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	const uint64_t delay = RD::get_singleton()->get_frame_delay() + 2;
	for (uint32_t i = 0; i < retired.size();) {
		if (p_all || frame > retired[i].frame + delay) {
			ffxContext ffx = retired[i].ffx;
			library.destroy_context(&ffx, nullptr);
			retired.remove_at_unordered(i);
		} else {
			i++;
		}
	}
}

void FSR4Effect::_callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args) {
	const Size2i internal_size = p_args->internal_size;
	const Size2i target_size = p_args->target_size;

	ffxDispatchDescUpscale desc = {};
	desc.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
	desc.commandList = (void *)p_driver->command_buffer_get_native_handle(p_command_buffer);
	desc.color = make_resource(p_args->color, FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT, internal_size, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
	desc.depth = make_resource(p_args->depth, FFX_API_SURFACE_FORMAT_R32_FLOAT, internal_size, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
	desc.motionVectors = make_resource(p_args->velocity, FFX_API_SURFACE_FORMAT_R16G16_FLOAT, internal_size, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
	desc.output = make_resource(p_args->output, FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT, target_size, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
	desc.jitterOffset = { float(p_args->jitter.x), float(p_args->jitter.y) };
	desc.motionVectorScale = { float(internal_size.width), float(internal_size.height) };
	desc.renderSize = { uint32_t(internal_size.width), uint32_t(internal_size.height) };
	desc.upscaleSize = { uint32_t(target_size.width), uint32_t(target_size.height) };
	desc.enableSharpening = p_args->sharpness > 0.0f;
	desc.sharpness = p_args->sharpness;
	desc.frameTimeDelta = p_args->delta_time * 1000.0f; // AMD wants milliseconds.
	desc.preExposure = 1.0f;
	desc.reset = p_args->reset;
	desc.cameraNear = p_args->z_near;
	desc.cameraFar = p_args->z_far;
	desc.cameraFovAngleVertical = p_args->fovy;
	desc.viewSpaceToMetersFactor = 1.0f;
	desc.flags = p_args->debug_view ? FFX_UPSCALE_FLAG_DRAW_DEBUG_VIEW : 0;

	ffxContext ffx = p_args->ffx;
	const ffxReturnCode_t result = library.dispatch(&ffx, &desc.header);
	if (result != FFX_API_RETURN_OK) {
		ERR_PRINT_ONCE(vformat("FSR 4: upscaling failed (code %d).", result));
	}
	p_args->owner->args_allocator.free(p_args);
}

#else

void FSR4Effect::_load() {}

FSR4Context *FSR4Effect::create_context(const Size2i &p_internal_size, const Size2i &p_target_size) {
	return nullptr;
}

void FSR4Effect::collect_retired(bool p_all) {}

void FSR4Effect::_callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args) {
	p_args->owner->args_allocator.free(p_args);
}

#endif // WINDOWS_ENABLED

FSR4Context::~FSR4Context() {
	if (ffx != nullptr) {
		owner->_retire(ffx);
	}
}

void FSR4Effect::_retire(void *p_ffx) {
	Retired entry;
	entry.ffx = p_ffx;
	entry.frame = RSG::rasterizer->get_frame_number();
	retired.push_back(entry);
}

FSR4Effect::FSR4Effect() {
	Vector<String> modes;
	modes.push_back("");
	depth_shader.initialize(modes);
	depth_shader_version = depth_shader.version_create();
	depth_pipeline = RD::get_singleton()->compute_pipeline_create(depth_shader.version_get_shader(depth_shader_version, 0));
	_load();
}

FSR4Effect::~FSR4Effect() {
	if (!retired.is_empty()) {
		// Waits until the GPU has finished everything.
		RD::get_singleton()->get_device_driver()->device_wait_idle();
		collect_retired(true);
	}
	RD::get_singleton()->free_rid(depth_pipeline);
	depth_shader.version_free(depth_shader_version);
}

FSR4Effect::Depth FSR4Effect::make_depth(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection &p_projection, float p_z_near, float p_z_far) {
	const Size2i internal_size = p_render_buffers->get_internal_size();
	if (!p_render_buffers->has_texture(RB_SCOPE_FSR4, RB_FSR4_DEPTH)) {
		p_render_buffers->create_texture(RB_SCOPE_FSR4, RB_FSR4_DEPTH, RD::DATA_FORMAT_R32_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT);
	}
	Depth depth;
	depth.texture = p_render_buffers->get_texture(RB_SCOPE_FSR4, RB_FSR4_DEPTH);

	DepthPushConstant push_constant = {};
	push_constant.size[0] = internal_size.width;
	push_constant.size[1] = internal_size.height;
	push_constant.z_near = p_z_near;
	push_constant.z_far = p_z_far;

	if (p_projection.is_orthogonal() && GLOBAL_GET_CACHED(bool, "rendering/scaling_3d/fsr4_ortho_depth")) {
		// FSR expects a perspective camera and misses uncovered ground in evenly spaced depth. The copy it gets is
		// bent so that the focus sits hero_distance metres from a pretend lens. The game's picture doesn't change.
		const float hero_distance = MAX(GLOBAL_GET_CACHED(float, "rendering/scaling_3d/fsr4_ortho_depth_m"), 0.1f);
		push_constant.convert = 1;
		push_constant.hero_distance = hero_distance;
		push_constant.focus = GLOBAL_GET_CACHED(float, "rendering/scaling_3d/fsr4_ortho_focus_m");
		depth.z_near = hero_distance * Math::exp(-4.0f);
		depth.z_far = hero_distance * Math::exp(4.0f);
		const float half_height = 1.0f / Math::abs(float(p_projection.columns[1][1]));
		depth.fovy = 2.0f * Math::atan(half_height / hero_distance);
	} else {
		const real_t fov = p_projection.get_fov();
		const real_t aspect = p_projection.get_aspect();
		depth.z_near = p_z_near;
		depth.z_far = p_z_far;
		depth.fovy = Math::deg_to_rad(p_projection.get_fovy(fov, 1.0 / aspect));
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	const RID shader = depth_shader.version_get_shader(depth_shader_version, 0);
	const RID sampler = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ sampler, p_render_buffers->get_depth_texture() }));
	RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, depth.texture);

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, depth_pipeline);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_source, u_dest), 0);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(DepthPushConstant));
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
	RD::get_singleton()->compute_list_end();
	return depth;
}

void FSR4Effect::upscale(const Parameters &p_params) {
	Ref<RenderSceneBuffersRD> rb = p_params.render_buffers;
	const Depth depth = make_depth(rb, p_params.projection, p_params.z_near, p_params.z_far);
	const RID depth_copy = depth.texture;

	CallbackArgs *args = args_allocator.alloc();
	args->owner = this;
	args->ffx = p_params.context->ffx;
	args->internal_size = rb->get_internal_size();
	args->target_size = rb->get_target_size();
	args->jitter = p_params.jitter;
	args->delta_time = p_params.delta_time;
	args->sharpness = CLAMP(GLOBAL_GET_CACHED(float, "rendering/scaling_3d/fsr4_sharpening"), 0.0f, 1.0f);
	args->debug_view = GLOBAL_GET_CACHED(bool, "rendering/scaling_3d/fsr4_debug");
	args->z_near = depth.z_near;
	args->z_far = depth.z_far;
	args->fovy = depth.fovy;

	const uint32_t history_serial = RenderingServer::get_fsr4_history_serial();
	args->reset = p_params.context->first_frame || p_params.context->history_serial != history_serial;
	p_params.context->first_frame = false;
	p_params.context->history_serial = history_serial;

	const RID color = rb->get_internal_texture();
	const RID velocity = rb->get_velocity_buffer(false);
	const RID output = rb->get_upscaled_texture();
	args->color = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, color);
	args->depth = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, depth_copy);
	args->velocity = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, velocity);
	args->output = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, output);

	const RD::CallbackResource resources[4] = {
		{ .rid = color, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = depth_copy, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = velocity, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = output, .usage = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE },
	};
	RD::get_singleton()->driver_callback_add((RenderingDeviceDriver::DriverCallback)_callback, args, VectorView<RD::CallbackResource>(resources, 4));
}
