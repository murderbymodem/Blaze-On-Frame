#version 450
layout(set = 0, binding = 1) uniform Values { vec4 value[4]; };
layout(location = 0) out vec4 color;
void main() { color = value[int(gl_FragCoord.x) & 3]; }
