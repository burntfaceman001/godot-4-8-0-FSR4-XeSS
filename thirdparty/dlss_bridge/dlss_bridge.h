// The functions of dlss_bridge.dll, our small library between the engine and NVIDIA's DLSS SDK.
//
// NVIDIA's link library for Windows only fits programs built with Microsoft's compiler, and the engine is built with
// MinGW. The bridge holds NVIDIA's part and offers it through plain C functions. Only plain types cross over.
// Results are NVSDK_NGX_Result codes: 1 is success, 0xBAD..... is an error.

#pragma once

#include <stdint.h>

#define DLSS_BRIDGE_VERSION 1
#define DLSS_BRIDGE_SUCCESS 1u

typedef struct DlssBridgeImage {
	uint64_t view;
	uint64_t image;
	int32_t format; // VkFormat.
	uint32_t width;
	uint32_t height;
} DlssBridgeImage;

typedef struct DlssBridgeSupport {
	int32_t available;
	int32_t needs_new_driver;
	uint32_t min_driver_major;
	uint32_t min_driver_minor;
	uint32_t init_result;
} DlssBridgeSupport;

typedef struct DlssBridgeEvaluate {
	DlssBridgeImage color; // Render size, linear HDR.
	DlssBridgeImage depth; // Reversed: near is 1.
	DlssBridgeImage velocity; // Towards the last frame's place.
	DlssBridgeImage output;
	float velocity_scale_x; // Turns the motion into render pixels.
	float velocity_scale_y;
	float jitter_x; // Render pixels.
	float jitter_y;
	float frame_time_ms;
	uint32_t reset;
} DlssBridgeEvaluate;

typedef struct DlssBridgeFunctions {
	uint32_t (*version)(void);
	// Call first. The paths are kept. Text is UTF-16.
	void (*setup)(const uint16_t *data_path, const uint16_t *library_path, const char *engine_version);
	uint32_t (*instance_extensions)(uint32_t *count, const char *const **names);
	uint32_t (*device_extensions)(void *instance, void *physical_device, uint32_t *count, const char *const **names);
	uint32_t (*start)(void *instance, void *physical_device, void *device, void *get_instance_proc_addr, void *get_device_proc_addr, DlssBridgeSupport *support);
	// Records into the command buffer. `quality` receives NVIDIA's number for the quality mode.
	uint32_t (*create)(void *command_buffer, uint32_t render_width, uint32_t render_height, uint32_t output_width, uint32_t output_height, void **feature, int32_t *quality);
	uint32_t (*evaluate)(void *command_buffer, void *feature, const DlssBridgeEvaluate *params);
	// Only when the graphics card is done with the feature.
	uint32_t (*release)(void *feature);
	void (*stop)(void);
} DlssBridgeFunctions;

// The only export: fills the table.
#define DLSS_BRIDGE_ENTRY "dlss_bridge_get_functions"
typedef void (*DlssBridgeGetFunctions)(DlssBridgeFunctions *functions);
