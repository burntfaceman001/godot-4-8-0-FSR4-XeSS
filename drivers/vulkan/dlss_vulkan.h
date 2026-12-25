/**************************************************************************/
/*  dlss_vulkan.h                                                         */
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

#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "drivers/vulkan/godot_vulkan.h"
#include "servers/rendering/rendering_device_driver.h"

#include "thirdparty/dlss_bridge/dlss_bridge.h"

// NVIDIA's DLSS on the Vulkan driver, through dlss_bridge.dll beside the executable. NVIDIA's library says itself which
// extensions it needs, before the instance and the device are made. It serves one device, the first one.
class DLSSVulkan {
	static inline bool loaded = false;
	static inline bool has_bridge = false;
	static inline bool running = false;
	static inline String status;
	static inline DlssBridgeFunctions functions = {};
	static inline VkDevice device = VK_NULL_HANDLE;
	static inline LocalVector<CharString> instance_extensions;
	static inline LocalVector<CharString> device_extensions;

	static void _load();
	static void _refuse(const String &p_status);

public:
	static const LocalVector<CharString> &find_instance_extensions();
	static const LocalVector<CharString> &find_device_extensions(VkInstance p_instance, VkPhysicalDevice p_physical_device);
	// An extension that isn't on doesn't end it here: NVIDIA's library decides, or a tool that answers in its place, such as
	// OptiScaler on another brand's card. The extension is the reason given when the library refuses. The callbacks say
	// whether one is on.
	template <typename InstanceHas, typename DeviceHas>
	static void start(VkInstance p_instance, VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, InstanceHas p_instance_has, DeviceHas p_device_has) {
		if (!has_bridge || device != VK_NULL_HANDLE) {
			return;
		}
		String missing;
		for (const CharString &name : instance_extensions) {
			if (missing.is_empty() && !p_instance_has(name)) {
				missing = String::utf8(name);
			}
		}
		for (const CharString &name : device_extensions) {
			if (missing.is_empty() && !p_device_has(name)) {
				missing = String::utf8(name);
			}
		}
		_start(p_instance, p_physical_device, p_device, p_get_device_proc_addr);
		if (!running && !missing.is_empty()) {
			status = vformat("the graphics card or driver has no %s", missing);
		}
	}
	static void _start(VkInstance p_instance, VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr);
	// Before the device is destroyed.
	static void stop(VkDevice p_device);
	static RenderingDeviceDriver::DLSSInterop get_interop(VkDevice p_device);
};
