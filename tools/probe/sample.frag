#version 450

layout(set = 0, binding = 0) uniform sampler2D src;
layout(location = 0) out vec4 out_color;

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 m = textureSize(src, 0) - 1;
    vec4 c = texelFetch(src, clamp(p, ivec2(0), m), 0);
    c += texelFetch(src, clamp(p + ivec2(1, 0), ivec2(0), m), 0);
    c += texelFetch(src, clamp(p + ivec2(0, 1), ivec2(0), m), 0);
    c += texelFetch(src, clamp(p + ivec2(1, 1), ivec2(0), m), 0);
    out_color = c * 0.25 + vec4(0.001);
}
