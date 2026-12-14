// Copyright 2026, rations.
// Distributed under the terms of the MIT License.
// SPDX-License-Identifier: MIT
#version 450

layout(location = 0) in vec3 smooth_colour;
layout(location = 1) flat in vec3 flat_colour;
layout(location = 2) flat in float use_flat;
layout(location = 0) out vec4 colour;

void main()
{
	colour = vec4(use_flat > 0.5 ? flat_colour : smooth_colour, 1.0);
}
