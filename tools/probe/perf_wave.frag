#version 450
layout(constant_id = 0) const int N = 8;
layout(constant_id = 1) const int MODE = 0;
layout(set = 0, binding = 0) uniform sampler2D tex[24];
layout(location = 0) out vec4 out_color;
void main()
{
    vec2 uv = gl_FragCoord.xy / 512.0;
    vec4 s[48];
    for (int i = 0; i < N; i++)
        s[i] = MODE == 1 ? sin(vec4(uv, uv.yx) * (1.0 + float(i)) + float(i))
                         : texture(tex[i % 24], uv * (1.0 + float(i) * 0.07));
    vec4 c = vec4(0.1);
    for (int r = 0; r < 3; r++)
        for (int i = 0; i < N; i++) {
            c = c * s[i] + s[(i * 7 + r + 3) % N];
            c = c / (1.0 + dot(c, c));
            if (MODE == 0 && (i & 3) == 0) c += texture(tex[(i + r) % 24], c.xy + uv) * 0.5;
            if (MODE == 2 && c.x > s[(i + r) % N].y) c = sqrt(abs(c.wzyx)) + s[i] * 0.1;
        }
    out_color = c;
}
