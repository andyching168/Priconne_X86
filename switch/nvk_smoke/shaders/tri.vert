#version 450
// SPDX-License-Identifier: MIT
layout(push_constant) uniform P { float t; } p;
layout(location = 0) out vec3 color;

void main() {
    const vec3 colors[3] = vec3[](vec3(1, 0.2, 0.2), vec3(0.2, 1, 0.2), vec3(0.2, 0.4, 1));
    float a = p.t + float(gl_VertexIndex) * 2.0943951; // 120 degrees apart
    gl_Position = vec4(0.6 * cos(a) * 9.0 / 16.0, 0.6 * sin(a), 0.0, 1.0);
    color = colors[gl_VertexIndex];
}
