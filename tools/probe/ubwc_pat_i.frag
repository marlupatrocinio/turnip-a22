#version 450
layout(location = 0) out ivec4 o;
uint pat(uint x, uint y, uint c)
{
    if ((((x >> 5) ^ (y >> 5)) & 1u) != 0u)
        return (c * 61u + 17u) & 255u;
    return (x * 13u + y * 7u + c * 61u) & 255u;
}
void main()
{
    uint x = uint(gl_FragCoord.x), y = uint(gl_FragCoord.y);
    o = ivec4(uvec4(pat(x, y, 0u), pat(x, y, 1u), pat(x, y, 2u), pat(x, y, 3u))) - ivec4(128);
}
