/**************************************************************************/
/*  xess.cpp                                                              */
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

#include "xess.h"

#include "core/os/os.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#define XESS_TYPES_ONLY
#include "thirdparty/xess/xess.h"

using namespace RendererRD;

namespace {

// These mirror xess_vk.h (XeSS SDK 3) without needing the Vulkan headers here.
XESS_PACK_B()
struct ImageViewInfo {
	uint64_t view = 0;
	uint64_t image = 0;
	uint32_t aspect = 1; // Colour.
	uint32_t base_mip = 0;
	uint32_t mip_count = 1;
	uint32_t base_layer = 0;
	uint32_t layer_count = 1;
	int32_t format = 0;
	uint32_t width = 0;
	uint32_t height = 0;
};

struct ExecuteParams {
	ImageViewInfo color;
	ImageViewInfo velocity;
	ImageViewInfo depth;
	ImageViewInfo exposure;
	ImageViewInfo responsive_mask;
	ImageViewInfo output;
	float jitter_x = 0.0f;
	float jitter_y = 0.0f;
	float exposure_scale = 1.0f;
	uint32_t reset_history = 0;
	uint32_t input_width = 0;
	uint32_t input_height = 0;
	xess_coord_t bases[6] = {};
};

struct InitParams {
	xess_2d_t output_resolution = {};
	xess_quality_settings_t quality = XESS_QUALITY_SETTING_QUALITY;
	uint32_t flags = 0;
	uint32_t creation_node_mask = 0;
	uint32_t visible_node_mask = 0;
	uint64_t temp_buffer_heap = 0;
	uint64_t buffer_heap_offset = 0;
	uint64_t temp_texture_heap = 0;
	uint64_t texture_heap_offset = 0;
	uint64_t pipeline_cache = 0;
};
XESS_PACK_E()

static_assert(sizeof(ImageViewInfo) == 48 && sizeof(ExecuteParams) == 6 * 48 + 24 + 6 * 8 && sizeof(InitParams) == 64);

constexpr int32_t VULKAN_FORMAT_RG16F = 83;
constexpr int32_t VULKAN_FORMAT_RGBA16F = 97;
constexpr int32_t VULKAN_FORMAT_R32F = 100;

struct Library {
	RenderingDeviceDriver::XeSSInterop interop;
	xess_result_t (*get_version)(xess_version_t *) = nullptr;
	xess_result_t (*get_driver_version)(xess_context_handle_t, xess_version_t *) = nullptr;
	xess_result_t (*create_context)(uint64_t, uint64_t, uint64_t, xess_context_handle_t *) = nullptr;
	xess_result_t (*destroy_context)(xess_context_handle_t) = nullptr;
	xess_result_t (*init)(xess_context_handle_t, const InitParams *) = nullptr;
	xess_result_t (*execute)(xess_context_handle_t, uint64_t, const ExecuteParams *) = nullptr;
	xess_result_t (*get_input_resolution)(xess_context_handle_t, const xess_2d_t *, xess_quality_settings_t, xess_2d_t *, xess_2d_t *, xess_2d_t *) = nullptr;
	xess_result_t (*set_velocity_scale)(xess_context_handle_t, float, float) = nullptr;
	xess_result_t (*set_logging)(xess_context_handle_t, xess_logging_level_t, xess_app_log_callback_t) = nullptr;
	xess_result_t (*is_optimal_driver)(xess_context_handle_t) = nullptr;
	String version;
} library;

void xess_message(const char *p_message, xess_logging_level_t p_level) {
	const String text = "XeSS: " + String::utf8(p_message);
	if (p_level == XESS_LOGGING_LEVEL_ERROR) {
		ERR_PRINT(text);
	} else {
		print_line(text);
	}
}

String version_text(const xess_version_t &p_version) {
	return vformat("%d.%d.%d", p_version.major, p_version.minor, p_version.patch);
}

ImageViewInfo make_view(uint64_t p_view, uint64_t p_image, int32_t p_format, const Size2i &p_size) {
	ImageViewInfo info;
	info.view = p_view;
	info.image = p_image;
	info.format = p_format;
	info.width = p_size.width;
	info.height = p_size.height;
	return info;
}

// The highest quality setting that accepts this render size. The settings differ in the sizes they take.
xess_quality_settings_t pick_quality(xess_context_handle_t p_handle, const Size2i &p_internal_size, const xess_2d_t &p_output) {
	if (p_internal_size.width >= int(p_output.x) && p_internal_size.height >= int(p_output.y)) {
		return XESS_QUALITY_SETTING_AA;
	}
	for (int i = XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS; i > XESS_QUALITY_SETTING_ULTRA_PERFORMANCE; i--) {
		const xess_quality_settings_t quality = xess_quality_settings_t(i);
		xess_2d_t optimal = {};
		xess_2d_t smallest = {};
		xess_2d_t largest = {};
		if (library.get_input_resolution(p_handle, &p_output, quality, &optimal, &smallest, &largest) != XESS_RESULT_SUCCESS) {
			continue;
		}
		if (p_internal_size.width >= int(smallest.x) && p_internal_size.height >= int(smallest.y) && p_internal_size.width <= int(largest.x) && p_internal_size.height <= int(largest.y)) {
			return quality;
		}
	}
	return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
}

} // namespace

void XeSSEffect::_load() {
	library.interop = RD::get_singleton()->get_device_driver()->get_xess_interop();
	if (library.interop.library == nullptr) {
		print_line(vformat("XeSS: not available (%s).", library.interop.status));
		return;
	}
	struct Symbol {
		const char *name;
		void **target;
	};
	const Symbol symbols[] = {
		{ "xessGetVersion", (void **)&library.get_version },
		{ "xessGetIntelXeFXVersion", (void **)&library.get_driver_version },
		{ "xessVKCreateContext", (void **)&library.create_context },
		{ "xessDestroyContext", (void **)&library.destroy_context },
		{ "xessVKInit", (void **)&library.init },
		{ "xessVKExecute", (void **)&library.execute },
		{ "xessGetOptimalInputResolution", (void **)&library.get_input_resolution },
		{ "xessSetVelocityScale", (void **)&library.set_velocity_scale },
		{ "xessSetLoggingCallback", (void **)&library.set_logging },
		{ "xessIsOptimalDriver", (void **)&library.is_optimal_driver },
	};
	for (const Symbol &symbol : symbols) {
		if (OS::get_singleton()->get_dynamic_library_symbol_handle(library.interop.library, symbol.name, *symbol.target) != OK || *symbol.target == nullptr) {
			print_line(vformat("XeSS: not available (%s is missing from libxess.dll).", symbol.name));
			return;
		}
	}
	xess_version_t version = {};
	library.get_version(&version);
	library.version = version_text(version);
	available = true;
	print_line(vformat("XeSS: available, version %s. Vulkan: %s.", library.version, library.interop.features));
	RenderingServer::set_xess_info(true, library.version);
}

XeSSContext *XeSSEffect::create_context(const Size2i &p_internal_size, const Size2i &p_target_size) {
	if (!available) {
		return nullptr;
	}
	const uint64_t started = OS::get_singleton()->get_ticks_msec();
	xess_context_handle_t handle = nullptr;
	xess_result_t result = library.create_context(library.interop.instance, library.interop.physical_device, library.interop.device, &handle);
	// Above zero is a warning, such as an old driver.
	if (result >= 0 && handle != nullptr) {
		library.set_logging(handle, XESS_LOGGING_LEVEL_WARNING, xess_message);
		InitParams params;
		params.output_resolution = { uint32_t(p_target_size.width), uint32_t(p_target_size.height) };
		params.quality = pick_quality(handle, p_internal_size, params.output_resolution);
		params.flags = XESS_INIT_FLAG_INVERTED_DEPTH | XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE;
		// Intel's library uploads its data on a queue that it picks itself.
		RenderingDeviceDriver *driver = RD::get_singleton()->get_device_driver();
		driver->queues_lock(true);
		result = library.init(handle, &params);
		driver->queues_lock(false);
		if (result >= 0) {
			// Godot's motion is in parts of the screen, XeSS wants pixels.
			library.set_velocity_scale(handle, p_internal_size.width, p_internal_size.height);

			xess_version_t driver_version = {};
			library.get_driver_version(handle, &driver_version);
			print_line(vformat("XeSS: running version %s, %dx%d to %dx%d, quality setting %d, %s, started in %d ms.%s",
					library.version, p_internal_size.width, p_internal_size.height, p_target_size.width, p_target_size.height, int(params.quality),
					driver_version.major > 0 ? "Intel driver version " + version_text(driver_version) : String("version for all cards"),
					OS::get_singleton()->get_ticks_msec() - started,
					library.is_optimal_driver(handle) == XESS_RESULT_WARNING_OLD_DRIVER ? " A newer graphics driver would work better." : ""));

			XeSSContext *context = memnew(XeSSContext);
			context->owner = this;
			context->handle = handle;
			return context;
		}
	}
	if (handle != nullptr) {
		library.destroy_context(handle);
	}
	ERR_PRINT(vformat("XeSS: Intel's library could not start (code %d). Using FSR 2 instead.", int(result)));
	available = false;
	RenderingServer::set_xess_info(false, String());
	return nullptr;
}

void XeSSEffect::collect_retired(bool p_all) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	const uint64_t delay = RD::get_singleton()->get_frame_delay() + 2;
	for (uint32_t i = 0; i < retired.size();) {
		if (p_all || frame > retired[i].frame + delay) {
			library.destroy_context((xess_context_handle_t)retired[i].handle);
			retired.remove_at_unordered(i);
		} else {
			i++;
		}
	}
}

void XeSSEffect::_callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args) {
	ExecuteParams params;
	params.color = make_view(p_args->color.view, p_args->color.image, VULKAN_FORMAT_RGBA16F, p_args->internal_size);
	params.velocity = make_view(p_args->velocity.view, p_args->velocity.image, VULKAN_FORMAT_RG16F, p_args->internal_size);
	params.depth = make_view(p_args->depth.view, p_args->depth.image, VULKAN_FORMAT_R32F, p_args->internal_size);
	params.output = make_view(p_args->output.view, p_args->output.image, VULKAN_FORMAT_RGBA16F, p_args->target_size);
	params.jitter_x = CLAMP(p_args->jitter.x, -0.5f, 0.5f);
	params.jitter_y = CLAMP(p_args->jitter.y, -0.5f, 0.5f);
	params.reset_history = p_args->reset;
	params.input_width = p_args->internal_size.width;
	params.input_height = p_args->internal_size.height;

	const xess_result_t result = library.execute((xess_context_handle_t)p_args->handle, p_driver->command_buffer_get_native_handle(p_command_buffer), &params);
	if (result < 0) {
		ERR_PRINT_ONCE(vformat("XeSS: upscaling failed (code %d).", int(result)));
	}
	p_args->owner->args_allocator.free(p_args);
}

XeSSContext::~XeSSContext() {
	if (handle != nullptr) {
		owner->_retire(handle);
	}
}

void XeSSEffect::_retire(void *p_handle) {
	Retired entry;
	entry.handle = p_handle;
	entry.frame = RSG::rasterizer->get_frame_number();
	retired.push_back(entry);
}

XeSSEffect::XeSSEffect() {
	Vector<String> modes;
	modes.push_back("");
	depth_shader.initialize(modes);
	depth_shader_version = depth_shader.version_create();
	depth_pipeline = RD::get_singleton()->compute_pipeline_create(depth_shader.version_get_shader(depth_shader_version, 0));
	_load();
}

XeSSEffect::~XeSSEffect() {
	if (!retired.is_empty()) {
		// Waits until the GPU has finished everything.
		RD::get_singleton()->get_device_driver()->device_wait_idle();
		collect_retired(true);
	}
	RD::get_singleton()->free_rid(depth_pipeline);
	depth_shader.version_free(depth_shader_version);
}

XeSSEffect::Image XeSSEffect::_get_image(RID p_texture) {
	Image image;
	image.view = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_texture);
	image.image = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_texture);
	return image;
}

void XeSSEffect::upscale(XeSSContext *p_context, const Ref<RenderSceneBuffersRD> &p_render_buffers, const Vector2 &p_jitter) {
	Ref<RenderSceneBuffersRD> rb = p_render_buffers;
	const Size2i internal_size = rb->get_internal_size();

	if (!rb->has_texture(RB_SCOPE_XESS, RB_XESS_DEPTH)) {
		rb->create_texture(RB_SCOPE_XESS, RB_XESS_DEPTH, RD::DATA_FORMAT_R32_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT);
	}
	const RID depth_copy = rb->get_texture(RB_SCOPE_XESS, RB_XESS_DEPTH);

	{
		DepthPushConstant push_constant = {};
		push_constant.size[0] = internal_size.width;
		push_constant.size[1] = internal_size.height;

		UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
		const RID shader = depth_shader.version_get_shader(depth_shader_version, 0);
		const RID sampler = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
		RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ sampler, rb->get_depth_texture() }));
		RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, depth_copy);

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, depth_pipeline);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_source, u_dest), 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(DepthPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	const RID color = rb->get_internal_texture();
	const RID velocity = rb->get_velocity_buffer(false);
	const RID output = rb->get_upscaled_texture();
	const uint32_t history_serial = RenderingServer::get_fsr4_history_serial();

	CallbackArgs *args = args_allocator.alloc();
	args->owner = this;
	args->handle = p_context->handle;
	args->color = _get_image(color);
	args->depth = _get_image(depth_copy);
	args->velocity = _get_image(velocity);
	args->output = _get_image(output);
	args->internal_size = internal_size;
	args->target_size = rb->get_target_size();
	args->jitter = p_jitter;
	args->reset = p_context->first_frame || p_context->history_serial != history_serial;
	p_context->first_frame = false;
	p_context->history_serial = history_serial;

	const RD::CallbackResource resources[4] = {
		{ .rid = color, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = depth_copy, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = velocity, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = output, .usage = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE },
	};
	RD::get_singleton()->driver_callback_add((RenderingDeviceDriver::DriverCallback)_callback, args, VectorView<RD::CallbackResource>(resources, 4));
}
