#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(r32f, set = 0, binding = 1) uniform restrict writeonly image2D dest_depth;

layout(push_constant, std430) uniform Params {
	ivec2 size;
	float z_near;
	float z_far;
	float focus;
	float hero_distance;
	bool convert;
	uint pad;
}
params;

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pos, params.size))) {
		return;
	}

	// 1 at the near plane, 0 at the far plane.
	float depth = texelFetch(source_depth, pos, 0).r;
	if (params.convert) {
		// Metres from the orthographic camera, then a pretend distance that grows exponentially, so that a step of
		// a few metres stands out equally at every depth, then reversed perspective depth.
		float z = params.z_far - depth * (params.z_far - params.z_near);
		float view = params.hero_distance * exp(clamp((z - params.focus) / params.hero_distance, -4.0, 4.0));
		float near = params.hero_distance * exp(-4.0);
		float far = params.hero_distance * exp(4.0);
		depth = clamp(near * (far - view) / (view * (far - near)), 0.0, 1.0);
	}
	imageStore(dest_depth, pos, vec4(depth));
}
