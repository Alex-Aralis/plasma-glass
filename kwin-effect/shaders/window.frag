#version 140

#include "outline.glsl"
#include "colormanagement.glsl"

// A Liquid Glass window (plasma-glass), as it has drawn itself but with the outline the effect gives its glass.
// Along that outline its own frame's edge shows, a hairline deep, and outside it the frame's shadow. What's
// further in stays where the window drew it, so text is never bent: the outline cuts it off, or where the glass
// reaches past the frame, the tint just inside the frame's edge goes on.

uniform sampler2D windowUnit;
uniform mat4 windowMatrix; // from 0..1 across the window with its shadow to texture coordinates
uniform vec4 area;         // the window with its shadow: top left and size
uniform float hairline;    // how deep the frame's own edge is (px)
uniform bool joined;       // it runs together with the glass next to it now
uniform float opacity;
uniform float brightness;

in vec2 vertex;

out vec4 fragColor;

float drawn(vec2 at)
{
    return sdfRoundedBox(at, box.xy, box.zw, cornerRadius);
}

void main(void)
{
    float f = outline(vertex);
    float d = drawn(vertex);
    vec2 g = slope(d, vertex);
    float cover = 1.0;
    // (inside glass that isn't joined to any other, it's surely this one's)
    if (nexts > 0 && (joined || f > -1.0) && !isMine(vertex)) {
        // over the glass next to it: that's drawn there; only this one's shadow falls between them
        cover = clamp(0.5 + f, 0.0, 1.0);
        if (cover <= 0.0) {
            discard;
        }
        f = ownShape(vertex);
    }
    // both px outside: where the frame's edge is, and which depth of it is to show here
    float show = mix(f, min(d, -hairline), smoothstep(hairline, 2.0 * hairline, -f));
    vec2 at = vertex;
    if (abs(show - d) > 0.01) {
        at += g / max(length(g), 1e-4) * (show - d);
    }
    vec2 uv = (at - area.xy) / area.zw;
    vec4 color = texture(windowUnit, (windowMatrix * vec4(uv, 0.0, 1.0)).xy) * cover * opacity;
    color.rgb *= brightness;
    fragColor = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(color));
}
