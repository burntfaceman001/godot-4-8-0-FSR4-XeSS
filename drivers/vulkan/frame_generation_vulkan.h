/**************************************************************************/
/*  frame_generation_vulkan.h                                             */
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

#include "drivers/vulkan/godot_vulkan.h"
#include "servers/rendering/rendering_device_driver.h"

// AMD FSR frame generation through AMD's own Vulkan DLLs, loaded at run time from the folder of the executable. Works on
// cards of every brand. AMD's swap chain replaces the normal one: it gives the engine images to draw into, makes a
// picture in between two of them, and shows both evenly spaced from a thread of its own.
//
// Everything here belongs to the thread that renders. The caller holds the locks of the engine's queues while it calls
// create_swap_chain, destroy_swap_chain, prepare and finish_frame, because AMD's code may wait for all of them.
class FrameGenerationVulkan {
public:
	struct QueueSlot {
		VkQueue queue = VK_NULL_HANDLE;
		uint32_t family = 0;
	};

	struct Queues {
		QueueSlot game;
		QueueSlot present;
		QueueSlot acquire;
		QueueSlot async_compute; // Null when the card has no fourth queue.
	};

private:
	struct Library;
	Library *library = nullptr;

	VkDevice device = VK_NULL_HANDLE;
	VkPhysicalDevice physical_device = VK_NULL_HANDLE;

	void *swap_chain_context = nullptr;
	VkSwapchainKHR swap_chain = VK_NULL_HANDLE;
	VkFormat swap_chain_format = VK_FORMAT_UNDEFINED;
	VkExtent2D swap_chain_size = {};

	void *generation_context = nullptr;
	uint32_t world_format = 0;
	Size2i max_render_size;

	uint64_t frame_id = 0;
	bool generating = false;
	bool failed = false;
	bool prepared = false;
	void *program_mutex = nullptr;
	String start_problem;

	bool _claim_program();
	void _release_program();
	void _create_generation_context(const RenderingDeviceDriver::FrameGenerationInput &p_input, uint32_t p_world_format);
	void _destroy_generation_context();
	bool _configure(bool p_enabled, const RenderingDeviceDriver::FrameGenerationInput *p_input);

public:
	// True when AMD's files are beside the executable. Can be asked before there is a device.
	static bool has_files();

	// Opens AMD's library. The answer is empty when it can run, or says why not.
	String load(VkPhysicalDevice p_physical_device, VkDevice p_device, void *p_get_device_proc_addr);

	bool is_active() const { return swap_chain != VK_NULL_HANDLE; }
	// True when AMD's library refused to run on this card. Trying again would only repeat it.
	bool has_failed() const { return failed; }
	// Why the last create_swap_chain failed, in words for the player.
	const String &get_start_problem() const { return start_problem; }
	VkResult create_swap_chain(const VkSwapchainCreateInfoKHR &p_create_info, const Queues &p_queues, VkSwapchainKHR &r_swap_chain);
	void destroy_swap_chain();

	VkResult get_images(uint32_t *r_count, VkImage *r_images) const;
	VkResult acquire(VkSemaphore p_semaphore, uint32_t *r_index) const;
	// Call just before present, also in frames without a prepare: those are shown as they are.
	void finish_frame();
	VkResult present(VkQueue p_queue, const VkPresentInfoKHR *p_info) const;
	// Pictures shown since the swap chain was made, real and generated ones.
	uint64_t get_present_count() const;

	// Hands over this frame's world picture, depth and motion. Records commands.
	void prepare(VkCommandBuffer p_command_buffer, const RenderingDeviceDriver::FrameGenerationInput &p_input);

	~FrameGenerationVulkan();
};
