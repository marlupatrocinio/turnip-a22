#version 450
layout(constant_id = 0) const int KIND = 0;
layout(set = 0, binding = 0) uniform sampler2D tex[24];
layout(set = 0, binding = 25) uniform U { vec4 lights[32]; } u;
layout(location = 0) out vec4 out_color;

vec3 light(vec3 n, vec3 v, vec3 p, vec3 alb, float r, int i)
{
    vec3 l = u.lights[i].xyz - p;
    float d2 = dot(l, l) + 0.01;
    l *= inversesqrt(d2);
    vec3 h = normalize(l + v);
    float nl = max(dot(n, l), 0.0), nh = max(dot(n, h), 0.0), nv = max(dot(n, v), 0.001);
    float a2 = r * r * r * r;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float k = (r + 1.0) * (r + 1.0) * 0.125;
    float g = nl / (nl * (1.0 - k) + k) * nv / (nv * (1.0 - k) + k);
    vec3 f = mix(vec3(0.04), alb, 0.3) + 0.96 * pow(1.0 - max(dot(h, v), 0.0), 5.0);
    return (alb * 0.318 + f * (a2 / (3.1416 * d * d) * g / (4.0 * nl * nv + 0.001))) * nl * u.lights[i].w / d2;
}

void main()
{
    vec2 uv = gl_FragCoord.xy / 512.0;
    if (KIND == 0) {
        out_color = texture(tex[0], uv) * texture(tex[1], uv * 2.0);
    } else if (KIND == 1) {
        vec4 a = texture(tex[0], uv), nm = texture(tex[1], uv * 1.5), m = texture(tex[2], uv * 0.7);
        vec3 n = normalize(nm.xyz * 2.0 - 1.0 + vec3(0, 0, 1)), p = vec3(uv, 0.0), v = normalize(vec3(0.3, 0.4, 1.0));
        vec3 c = a.rgb * 0.03;
        for (int i = 0; i < 6; i++) c += light(n, v, p, a.rgb, clamp(m.g, 0.1, 1.0), i);
        out_color = vec4(c / (c + 1.0), 1.0);
    } else if (KIND == 2) {
        vec4 s[8];
        for (int i = 0; i < 8; i++) s[i] = texture(tex[i], uv * (1.0 + float(i) * 0.13));
        vec4 c = vec4(0), w = vec4(0);
        for (int i = 0; i < 8; i++)
            for (int j = i + 1; j < 8; j++) {
                vec4 d = s[i] - s[j];
                vec4 e = exp2(-d * d * 4.0);
                c += e * s[(i + j) & 7]; w += e;
            }
        out_color = c / w;
    } else if (KIND == 3) {
        vec4 c = vec4(0);
        for (int i = 0; i < 24; i++) c += texture(tex[i], uv * (0.5 + float(i) * 0.05));
        out_color = c / 24.0;
    } else {
        vec4 a = texture(tex[0], uv);
        vec3 p = vec3(uv, 0.0), c = vec3(0);
        int n = 4 + int(a.r * 24.0);
        for (int i = 0; i < n; i++) {
            float d = distance(u.lights[i].xy, uv);
            if (d < 1.0) c += light(normalize(a.xyz + vec3(0, 0, 1)), vec3(0, 0, 1), p, a.rgb, 0.4, i);
        }
        out_color = vec4(c / (c + 1.0), 1.0);
    }
}
