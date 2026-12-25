/**************************************************************************/
/*  dlss.h                                                                */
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

#pragma once

#include "core/templates/local_vector.h"
#include "core/templates/paged_allocator.h"
#include "servers/rendering/renderer_rd/effects/fsr4.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/rendering_device_driver.h"

#include "thirdparty/dlss_bridge/dlss_bridge.h"

namespace RendererRD {

class DLSSEffect;

// One upscaler history. Owned by the render buffers; NVIDIA's side is destroyed later, when the GPU is done with it.
struct DLSSContext {
	struct Feature {
		void *handle = nullptr; // Made in the first frame, because that needs a command buffer.
		bool failed = false;
	};

	DLSSEffect *owner = nullptr;
	Feature *feature = nullptr;
	uint32_t history_serial = 0;
	bool first_frame = true;

	~DLSSContext();
};

// NVIDIA DLSS Super Resolution. The Vulkan driver loads the library (DLSSInterop).
class DLSSEffect {
	friend struct DLSSContext;

	struct Retired {
		DLSSContext::Feature *feature = nullptr;
		uint64_t frame = 0;
	};

	struct CallbackArgs {
		DLSSEffect *owner = nullptr;
		DLSSContext::Feature *feature = nullptr;
		DlssBridgeEvaluate evaluate = {};
	};

	const DlssBridgeFunctions *functions = nullptr;
	PagedAllocator<CallbackArgs, true, 16> args_allocator;
	LocalVector<Retired> retired;

	void _retire(DLSSContext::Feature *p_feature);
	static DlssBridgeImage _get_image(RID p_texture, const Size2i &p_size);
	static void _callback(RenderingDeviceDriver *p_driver, RenderingDeviceDriver::CommandBufferID p_command_buffer, CallbackArgs *p_args);

public:
	struct Parameters {
		DLSSContext *context = nullptr;
		FSR4Effect *fsr4 = nullptr; // Makes the depth.
		Ref<RenderSceneBuffersRD> render_buffers;
		Projection projection;
		float z_near = 0.0f;
		float z_far = 0.0f;
		Vector2 jitter; // In pixels of the internal size.
		float delta_time = 0.0f;
	};

	DLSSEffect();
	~DLSSEffect();

	// Null when DLSS is not available; the caller then uses FSR 2.
	DLSSContext *create_context();
	void upscale(const Parameters &p_params);
	// Call once a frame: destroys features that the GPU has finished with.
	void collect_retired(bool p_all = false);
};

} // namespace RendererRD
