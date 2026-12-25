/**************************************************************************/
/*  dlss.cpp                                                              */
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

#include "dlss.h"

#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

static const char *quality_name(int p_quality) {
	// NVSDK_NGX_PerfQuality_Value.
	switch (p_quality) {
		case 0:
			return "Performance";
		case 1:
			return "Balanced";
		case 2:
			return "Quality";
		case 3:
			return "Ultra Performance";
		case 5:
			return "DLAA";
		default:
			return "unknown quality";
	}
}

DLSSEffect::DLSSEffect() {
	const RenderingDeviceDriver::DLSSInterop interop = RD::get_singleton()->get_device_driver()->get_dlss_interop();
	functions = (const DlssBridgeFunctions *)interop.functions;
	RenderingServer::set_dlss_info(functions != nullptr, interop.status);
	print_line(functions != nullptr ? String("DLSS: available.") : vformat("DLSS: not available (%s).", interop.status));
}

DLSSEffect::~DLSSEffect() {
	if (!retired.is_empty()) {
		// Waits until the GPU has finished everything.
		RD::get_singleton()->get_device_driver()->device_wait_idle();
		collect_retired(true);
	}
}

DLSSContext *DLSSEffect::create_context() {
	if (functions == nullptr) {
		return nullptr;
	}
	DLSSContext *context = memnew(DLSSContext);
	context->owner = this;
	context->feature = memnew(DLSSContext::Feature);
	return context;
}

DLSSContext::~DLSSContext() {
	owner->_retire(feature);
}

void DLSSEffect::_retire(DLSSContext::Feature *p_feature) {
	Retired entry;
	entry.feature = p_feature;
	entry.frame = RSG::rasterizer->get_frame_number();
	retired.push_back(entry);
}

void DLSSEffect::collect_retired(bool p_all) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	const uint64_t delay = RD::get_singleton()->get_frame_delay() + 2;
	for (uint32_t i = 0; i < retired.size();) {
		if (p_all || frame > retired[i].frame + delay) {
			if (retired[i].feature->handle != nullptr) {
				functions->release(retired[i].feature->handle);
			}
			memdelete(retired[i].feature);
			retired.remove_at_unordered(i);
		} else {
			i++;
		}
	}
}

DlssBridgeImage DLSSEffect::_get_image(RID p_texture, const Size2i &p_size) {
	RD *rd = RD::get_singleton();
	DlssBridgeImage image = {};
	image.view = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_texture);
	image.image = rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_texture);
	image.format = int32_t(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_texture));
	image.width = p_size.width;
	image.height = p_size.height;
	return image;
}

void DLSSEffect::_callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args) {
	const DlssBridgeFunctions *functions = p_args->owner->functions;
	DLSSContext::Feature *feature = p_args->feature;
	const DlssBridgeEvaluate &evaluate = p_args->evaluate;
	void *command_buffer = (void *)p_driver->command_buffer_get_native_handle(p_command_buffer);

	if (feature->handle == nullptr && !feature->failed) {
		int32_t quality = 0;
		const uint32_t result = functions->create(command_buffer, evaluate.color.width, evaluate.color.height, evaluate.output.width, evaluate.output.height, &feature->handle, &quality);
		if (result == DLSS_BRIDGE_SUCCESS && feature->handle != nullptr) {
			print_line(vformat("DLSS: running, %dx%d to %dx%d, %s.", evaluate.color.width, evaluate.color.height, evaluate.output.width, evaluate.output.height, quality_name(quality)));
		} else {
			feature->failed = true;
			const String problem = vformat("NVIDIA's library refused %dx%d to %dx%d, code 0x%x", evaluate.color.width, evaluate.color.height, evaluate.output.width, evaluate.output.height, result);
			ERR_PRINT("DLSS: " + problem + ". Using FSR 2 instead.");
			RenderingServer::set_dlss_info(false, problem);
		}
	}
	if (!feature->failed) {
		const uint32_t result = functions->evaluate(command_buffer, feature->handle, &evaluate);
		if (result != DLSS_BRIDGE_SUCCESS) {
			feature->failed = true;
			ERR_PRINT(vformat("DLSS: upscaling failed (code 0x%x). Using FSR 2 instead.", result));
			RenderingServer::set_dlss_info(false, vformat("upscaling failed, code 0x%x", result));
		}
	}
	p_args->owner->args_allocator.free(p_args);
}

void DLSSEffect::upscale(const Parameters &p_params) {
	Ref<RenderSceneBuffersRD> rb = p_params.render_buffers;
	DLSSContext *context = p_params.context;
	const Size2i internal_size = rb->get_internal_size();
	// DLSS expects the depth of a perspective camera, so an orthographic one gets the same bent copy as FSR 4.
	const RID depth = p_params.fsr4->make_depth(rb, p_params.projection, p_params.z_near, p_params.z_far).texture;
	const RID color = rb->get_internal_texture();
	const RID velocity = rb->get_velocity_buffer(false);
	const RID output = rb->get_upscaled_texture();
	const uint32_t history_serial = RenderingServer::get_fsr4_history_serial();

	CallbackArgs *args = args_allocator.alloc();
	args->owner = this;
	args->feature = context->feature;
	DlssBridgeEvaluate &evaluate = args->evaluate;
	evaluate.color = _get_image(color, internal_size);
	evaluate.depth = _get_image(depth, internal_size);
	evaluate.velocity = _get_image(velocity, internal_size);
	evaluate.output = _get_image(output, rb->get_target_size());
	// Godot's motion is in parts of the screen, DLSS wants pixels.
	evaluate.velocity_scale_x = internal_size.width;
	evaluate.velocity_scale_y = internal_size.height;
	evaluate.jitter_x = p_params.jitter.x;
	evaluate.jitter_y = p_params.jitter.y;
	evaluate.frame_time_ms = p_params.delta_time * 1000.0f;
	evaluate.reset = context->first_frame || context->history_serial != history_serial;
	context->first_frame = false;
	context->history_serial = history_serial;

	const RD::CallbackResource resources[4] = {
		{ .rid = color, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = depth, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = velocity, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = output, .usage = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE },
	};
	RD::get_singleton()->driver_callback_add((RenderingDeviceDriver::DriverCallback)_callback, args, VectorView<RD::CallbackResource>(resources, 4));
}
