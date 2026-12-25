/**************************************************************************/
/*  dlss_vulkan.cpp                                                       */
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

#include "dlss_vulkan.h"

#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/version.h"

void DLSSVulkan::_refuse(const String &p_status) {
	has_bridge = false;
	status = p_status;
}

void DLSSVulkan::_load() {
	if (loaded) {
		return;
	}
	loaded = true;
#ifdef WINDOWS_ENABLED
	const String folder = OS::get_singleton()->get_executable_path().get_base_dir();
	for (const char *name : { "dlss_bridge.dll", "nvngx_dlss.dll" }) {
		if (!FileAccess::exists(folder.path_join(name))) {
			status = folder.path_join(name) + " not found";
			return;
		}
	}
	void *library = nullptr;
	if (OS::get_singleton()->open_dynamic_library(folder.path_join("dlss_bridge.dll"), library) != OK || library == nullptr) {
		status = "dlss_bridge.dll could not be opened, is the Microsoft Visual C++ Redistributable installed?";
		return;
	}
	void *entry = nullptr;
	if (OS::get_singleton()->get_dynamic_library_symbol_handle(library, DLSS_BRIDGE_ENTRY, entry) != OK || entry == nullptr) {
		status = "dlss_bridge.dll is not the right file";
		return;
	}
	((DlssBridgeGetFunctions)entry)(&functions);
	if (functions.version() != DLSS_BRIDGE_VERSION) {
		status = "dlss_bridge.dll belongs to another build of the engine";
		return;
	}
	// NVIDIA's library writes its logs to the first folder and looks for nvngx_dlss.dll in the second.
	const Char16String data_path = OS::get_singleton()->get_user_data_dir().replace_char('/', '\\').utf16();
	const Char16String library_path = folder.replace_char('/', '\\').utf16();
	functions.setup((const uint16_t *)data_path.get_data(), (const uint16_t *)library_path.get_data(), GODOT_VERSION_NUMBER);
	has_bridge = true;
#else
	status = "Windows only";
#endif
}

const LocalVector<CharString> &DLSSVulkan::find_instance_extensions() {
	_load();
	instance_extensions.clear();
	if (has_bridge) {
		uint32_t count = 0;
		const char *const *names = nullptr;
		const uint32_t result = functions.instance_extensions(&count, &names);
		if (result != DLSS_BRIDGE_SUCCESS) {
			_refuse(vformat("no NVIDIA driver with DLSS, code 0x%x", result));
		}
		for (uint32_t i = 0; i < count; i++) {
			instance_extensions.push_back(CharString(names[i]));
		}
	}
	return instance_extensions;
}

const LocalVector<CharString> &DLSSVulkan::find_device_extensions(VkInstance p_instance, VkPhysicalDevice p_physical_device) {
	if (device != VK_NULL_HANDLE) {
		return device_extensions; // A second device. It goes without DLSS.
	}
	device_extensions.clear();
	if (has_bridge) {
		uint32_t count = 0;
		const char *const *names = nullptr;
		const uint32_t result = functions.device_extensions(p_instance, p_physical_device, &count, &names);
		if (result != DLSS_BRIDGE_SUCCESS) {
			_refuse(vformat("the graphics card is not supported, code 0x%x", result));
		}
		for (uint32_t i = 0; i < count; i++) {
			// The older form of an extension that the engine always uses. Both together are not allowed.
			if (strcmp(names[i], "VK_EXT_buffer_device_address") != 0) {
				device_extensions.push_back(CharString(names[i]));
			}
		}
	}
	return device_extensions;
}

void DLSSVulkan::_start(VkInstance p_instance, VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr) {
	DlssBridgeSupport support = {};
	const uint32_t result = functions.start(p_instance, p_physical_device, p_device, (void *)vkGetInstanceProcAddr, (void *)p_get_device_proc_addr, &support);
	if (result != DLSS_BRIDGE_SUCCESS) {
		_refuse(vformat("NVIDIA's library did not start, code 0x%x", result));
		return;
	}
	device = p_device;
	if (support.needs_new_driver) {
		status = vformat("needs NVIDIA driver %d.%02d or newer", support.min_driver_major, support.min_driver_minor);
	} else if (!support.available) {
		status = vformat("needs a GeForce RTX card, code 0x%x", support.init_result);
	} else {
		status = String();
		running = true;
	}
}

void DLSSVulkan::stop(VkDevice p_device) {
	if (p_device == device && device != VK_NULL_HANDLE) {
		functions.stop();
		device = VK_NULL_HANDLE;
		running = false;
	}
}

RenderingDeviceDriver::DLSSInterop DLSSVulkan::get_interop(VkDevice p_device) {
	RenderingDeviceDriver::DLSSInterop interop;
	if (running && p_device == device) {
		interop.functions = &functions;
	}
	interop.status = status;
	return interop;
}
