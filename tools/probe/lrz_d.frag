#version 450
layout(push_constant) uniform PC { vec4 color; float z; float fz; };
layout(location = 0) out vec4 o;
void main() { o = color; gl_FragDepth = fz; }
