/**************************************************************************/
/*  xess.h                                                                */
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

#define RB_SCOPE_XESS SNAME("xess")
#define RB_XESS_DEPTH SNAME("depth")

namespace RendererRD {

class XeSSEffect;

// One upscaler history. Owned by the render buffers; Intel's side is destroyed later, when the GPU is done with it.
struct XeSSContext {
	XeSSEffect *owner = nullptr;
	void *handle = nullptr;
	uint32_t history_serial = 0;
	bool first_frame = true;

	~XeSSContext();
};

// Intel XeSS Super Resolution through Intel's own Vulkan DLL. The Vulkan driver opens it (XeSSInterop).
class XeSSEffect {
	friend struct XeSSContext;

	// The layout of fsr4_depth.glsl. XeSS only compares depths, so it gets the plain copy.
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
		void *handle = nullptr;
		uint64_t frame = 0;
	};

	struct Image {
		uint64_t view = 0;
		uint64_t image = 0;
	};

	struct CallbackArgs {
		XeSSEffect *owner = nullptr;
		void *handle = nullptr;
		Image color;
		Image depth;
		Image velocity;
		Image output;
		Size2i internal_size;
		Size2i target_size;
		Vector2 jitter;
		bool reset = false;
	};

	Fsr4DepthShaderRD depth_shader;
	RID depth_shader_version;
	RID depth_pipeline;

	PagedAllocator<CallbackArgs, true, 16> args_allocator;
	LocalVector<Retired> retired;
	bool available = false;

	void _load();
	void _retire(void *p_handle);
	static Image _get_image(RID p_texture);
	static void _callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args);

public:
	XeSSEffect();
	~XeSSEffect();

	// Null when Intel's library refuses; the caller then uses FSR 2.
	XeSSContext *create_context(const Size2i &p_internal_size, const Size2i &p_target_size);
	// p_jitter is in pixels of the internal size.
	void upscale(XeSSContext *p_context, const Ref<RenderSceneBuffersRD> &p_render_buffers, const Vector2 &p_jitter);
	// Call once a frame: destroys contexts that the GPU has finished with.
	void collect_retired(bool p_all = false);
};

} // namespace RendererRD
