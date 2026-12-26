#version 140
uniform sampler2D texUnit;
uniform float offset;
uniform vec2 halfpixel;
uniform vec4 within;  // plasma-glass: a part of it (left, bottom, right, top), whose edge goes on past it
uniform float beyond; // but for this much of what's really there (1: all)

in vec2 uv;

out vec4 fragColor;

vec4 at(vec2 p)
{
    vec4 there = texture2D(texUnit, p);
    return beyond >= 1.0 ? there : mix(texture2D(texUnit, clamp(p, within.xy, within.zw)), there, beyond);
}

void main(void)
{
    vec4 sum = at(uv) * 4.0;
    sum += at(uv - halfpixel.xy * offset);
    sum += at(uv + halfpixel.xy * offset);
    sum += at(uv + vec2(halfpixel.x, -halfpixel.y) * offset);
    sum += at(uv - vec2(halfpixel.x, -halfpixel.y) * offset);

    fragColor = sum / 8.0;
}
