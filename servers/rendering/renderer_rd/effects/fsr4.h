/**************************************************************************/
/*  fsr4.h                                                                */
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

#pragma once

#include "core/templates/local_vector.h"
#include "core/templates/paged_allocator.h"
#include "servers/rendering/renderer_rd/shaders/effects/fsr4_depth.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/rendering_device_driver.h"

#define RB_SCOPE_FSR4 SNAME("fsr4")
#define RB_FSR4_DEPTH SNAME("depth")

namespace RendererRD {

class FSR4Effect;

// One upscaler history. Owned by the render buffers; the AMD side is destroyed later, when the GPU is done with it.
struct FSR4Context {
	FSR4Effect *owner = nullptr;
	void *ffx = nullptr;
	uint32_t history_serial = 0;
	bool first_frame = true;

	~FSR4Context();
};

// AMD FSR 4 through AMD's own Vulkan DLLs, loaded at run time from the folder of the executable.
class FSR4Effect {
	friend struct FSR4Context;

	struct DepthPushConstant {
		int32_t size[2];
		float z_near;
		float z_far;
		float focus;
		float hero_distance;
		uint32_t convert;
		uint32_t pad;
	};

	struct Retired {
		void *ffx = nullptr;
		uint64_t frame = 0;
	};

	struct CallbackArgs {
		FSR4Effect *owner = nullptr;
		void *ffx = nullptr;
		uint64_t color = 0;
		uint64_t depth = 0;
		uint64_t velocity = 0;
		uint64_t output = 0;
		Size2i internal_size;
		Size2i target_size;
		Vector2 jitter;
		float delta_time = 0.0f;
		float z_near = 0.0f;
		float z_far = 0.0f;
		float fovy = 0.0f;
		float sharpness = 0.0f;
		bool reset = false;
		bool debug_view = false;
	};

	Fsr4DepthShaderRD depth_shader;
	RID depth_shader_version;
	RID depth_pipeline;

	PagedAllocator<CallbackArgs, true, 16> args_allocator;
	LocalVector<Retired> retired;
	bool available = false;

	void _load();
	void _retire(void *p_ffx);
	static void _callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args);

public:
	struct Parameters {
		FSR4Context *context = nullptr;
		Ref<RenderSceneBuffersRD> render_buffers;
		Projection projection;
		float z_near = 0.0f;
		float z_far = 0.0f;
		Vector2 jitter;
		float delta_time = 0.0f;
	};

	FSR4Effect();
	~FSR4Effect();

	bool is_available() const { return available; }

	// The depth that AMD's libraries get, also for frame generation.
	struct Depth {
		RID texture;
		float z_near = 0.0f;
		float z_far = 0.0f;
		float fovy = 0.0f;
	};
	Depth make_depth(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection &p_projection, float p_z_near, float p_z_far);
	// Null when AMD's library refuses; the caller then uses FSR 2.
	FSR4Context *create_context(const Size2i &p_internal_size, const Size2i &p_target_size);
	void upscale(const Parameters &p_params);
	// Call once a frame: destroys contexts that the GPU has finished with.
	void collect_retired(bool p_all = false);
};

} // namespace RendererRD
