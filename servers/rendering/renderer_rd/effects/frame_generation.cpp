/**************************************************************************/
/*  frame_generation.cpp                                                  */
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

#include "frame_generation.h"

#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_server.h"

using namespace RendererRD;

bool FrameGenerationEffect::is_used_by(const Ref<RenderSceneBuffersRD> &p_render_buffers) {
	const RID main_render_target = RenderingServer::get_frame_generation_render_target();
	if (main_render_target.is_null() || p_render_buffers->get_render_target() != main_render_target || p_render_buffers->get_view_count() > 1) {
		return false;
	}
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	if (texture_storage->render_target_is_using_hdr(main_render_target) || texture_storage->render_target_get_msaa(main_render_target) != RSE::VIEWPORT_MSAA_DISABLED) {
		WARN_PRINT_ONCE("Frame generation does not work with HDR 2D or 2D MSAA. Only real frames are shown.");
		return false;
	}
	return true;
}

void FrameGenerationEffect::_callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args) {
	p_driver->frame_generation_prepare(p_command_buffer, p_args->input);
	p_args->owner->args_allocator.free(p_args);
}

void FrameGenerationEffect::prepare(const Parameters &p_params) {
	Ref<RenderSceneBuffersRD> rb = p_params.render_buffers;
	const Size2i display_size = rb->get_target_size();

	// The interface is drawn into the same image later, so the picture is copied here.
	if (!rb->has_texture(RB_SCOPE_FRAME_GENERATION, RB_FRAME_GENERATION_WORLD)) {
		rb->create_texture(RB_SCOPE_FRAME_GENERATION, RB_FRAME_GENERATION_WORLD, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT, RD::TEXTURE_SAMPLES_1, display_size);
	}
	const RID world = rb->get_texture(RB_SCOPE_FRAME_GENERATION, RB_FRAME_GENERATION_WORLD);
	const RID picture = TextureStorage::get_singleton()->render_target_get_rd_texture(rb->get_render_target());
	RD::get_singleton()->texture_copy(picture, world, Vector3(), Vector3(), Vector3(display_size.width, display_size.height, 1), 0, 0, 0, 0);

	const FSR4Effect::Depth depth = p_params.fsr4->make_depth(rb, p_params.projection, p_params.z_near, p_params.z_far);
	const RID velocity = rb->get_velocity_buffer(false);

	CallbackArgs *args = args_allocator.alloc();
	args->owner = this;
	RenderingDeviceDriver::FrameGenerationInput &input = args->input;
	input.world = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, world);
	input.depth = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, depth.texture);
	input.velocity = RD::get_singleton()->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, velocity);
	input.world_format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	input.display_size = display_size;
	input.render_size = rb->get_internal_size();
	input.jitter = p_params.jitter;
	input.camera = p_params.camera;
	input.delta_time = p_params.delta_time;
	input.z_near = depth.z_near;
	input.z_far = depth.z_far;
	input.fovy = depth.fovy;
	const uint32_t serial = RenderingServer::get_fsr4_history_serial();
	input.reset = serial != history_serial;
	history_serial = serial;

	const RD::CallbackResource resources[3] = {
		{ .rid = world, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = depth.texture, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ .rid = velocity, .usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
	};
	RD::get_singleton()->driver_callback_add((RenderingDeviceDriver::DriverCallback)_callback, args, VectorView<RD::CallbackResource>(resources, 3));
}
