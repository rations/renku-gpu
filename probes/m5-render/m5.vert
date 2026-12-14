// Copyright 2026, rations.
// Distributed under the terms of the MIT License.
// SPDX-License-Identifier: MIT
//
// M5 probe: a square in one flat colour, and a triangle whose colour is
// interpolated, all corners on whole pixels of a 256x256 image.
#version 450

layout(location = 0) out vec3 smooth_colour;
layout(location = 1) flat out vec3 flat_colour;
layout(location = 2) flat out float use_flat;

// Pixel coordinates; x/128 - 1 is exact in binary.
const vec2 corners[9] = vec2[](
	// the square, two triangles
	vec2(16, 16), vec2(112, 16), vec2(16, 112),
	vec2(112, 16), vec2(112, 112), vec2(16, 112),
	// the triangle
	vec2(136, 16), vec2(240, 16), vec2(188, 240));

const vec3 colours[9] = vec3[](
	vec3(1, 0.2, 0), vec3(1, 0.2, 0), vec3(1, 0.2, 0),
	vec3(1, 0.2, 0), vec3(1, 0.2, 0), vec3(1, 0.2, 0),
	vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1));

void main()
{
	vec2 p = corners[gl_VertexIndex];
	gl_Position = vec4(p.x / 128.0 - 1.0, p.y / 128.0 - 1.0, 0.0, 1.0);
	smooth_colour = colours[gl_VertexIndex];
	flat_colour = colours[gl_VertexIndex];
	use_flat = gl_VertexIndex < 6 ? 1.0 : 0.0;
}
