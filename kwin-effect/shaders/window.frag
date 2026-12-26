#version 140

#include "outline.glsl"
#include "colormanagement.glsl"

// A Liquid Glass window (plasma-glass), as it has drawn itself but with the outline the effect gives its glass.
// Along that outline its own frame's edge shows, a hairline deep, and outside it the frame's shadow. What's
// further in stays where the window drew it, so text is never bent: the outline cuts it off, or where the glass
// reaches past the frame, the tint just inside the frame's edge goes on.
//
// While it comes up as a bubble, or splits off the panel or the screen's side, and as it goes back, the glass is
// only part of the frame, or outside it: the frame's edge runs round the drop and its neck, its tint fills them, and
// what's in the window grows with it and shows as it opens.

uniform sampler2D windowUnit;
uniform mat4 windowMatrix; // from 0..1 across the window with its shadow to texture coordinates
uniform vec4 area;         // the window with its shadow: top left and size
uniform vec4 frame;        // the frame the window drew: centre and half size, and its corners (the glass fills it,
uniform vec4 frameRadius;  // but while it's a bubble)
uniform vec4 bubble;       // whether it's one now (0, 1, or 2 if it splits off something); how much of what's in the window shows; how big that
                           // is; and how far it has opened (0..1)
uniform float settled;     // how nearly that's the window's own frame, coming home (0..1)
uniform vec2 middle;       // what of the window is in the bubble's middle, px from the frame's
uniform float hairline;    // how deep the frame's own edge is (px)
uniform bool joined;       // it runs together with the glass next to it now
uniform float opacity;
uniform float brightness;

in vec2 vertex;

out vec4 fragColor;

float drawn(vec2 at)
{
    return sdfRoundedBox(at, frame.xy, frame.zw, frameRadius);
}

vec4 windowAt(vec2 at)
{
    vec2 uv = (at - area.xy) / area.zw;
    // (there's nothing past it: where it meets the screen's edge or a panel its frame ends there, with no shadow)
    vec2 past = max(abs(at - area.xy - 0.5 * area.zw) - 0.5 * area.zw, 0.0);
    return texture(windowUnit, (windowMatrix * vec4(uv, 0.0, 1.0)).xy) * clamp(1.0 - max(past.x, past.y), 0.0, 1.0);
}

// The bubble at px `at`, f px outside its outline, which faces `facing` there
vec4 bubbleAt(vec2 at, float f, vec2 facing)
{
    float r = max(max(frameRadius.x, frameRadius.y), max(frameRadius.z, frameRadius.w));
    vec2 inside = at - box.xy;
    // what's in the window, about the bubble's middle; and the frame's tint, as it is beside that
    vec2 from = frame.xy + middle + inside / bubble.z;
    float reach = max(frame.w - r - 1.0, 0.0);
    // (halfway down it for one that splits off: a header or footer may be tinted otherwise, and its neck is neither)
    vec4 color = windowAt(vec2(frame.x - frame.z + 3.0 * hairline, bubble.x > 1.5 ? frame.y : clamp(from.y, frame.y - reach, frame.y + reach)));
    if (bubble.y > 0.0) {
        // (fading towards the bubble's edge while that cuts through it; none of it is in its neck)
        float in1 = bubble.x > 1.5 ? min(-f, -ownShape(at)) : -f;
        float clear = smoothstep(hairline, 2.0 * hairline, -drawn(from)) * smoothstep(0.0, hairline * (1.0 + 40.0 * (1.0 - bubble.w)), in1 - hairline);
        color = mix(color, windowAt(from), bubble.y * clear);
    }
    float edge = 1.0 - smoothstep(hairline, 2.0 * hairline, -f);
    if (edge > 0.0) {
        // the frame's edge, from the same side of it: as deep as here, or out in its shadow, which a drop has
        // little of yet
        vec4 rim;
        if (bubble.x > 1.5) {
            // (or, as its neck has sides the frame hasn't, from the corner that faces the same way)
            vec2 corner = vec2(facing.x < 0.0 ? -1.0 : 1.0, facing.y < 0.0 ? -1.0 : 1.0) * (frame.zw - r);
            // what it splits off throws no shadow of the drop's: that fades along the neck
            float out1 = f > 0.0 ? mix(f, max(f, ownShape(at)), smoothstep(0.0, 3.0, f) * (1.0 - smoothstep(0.0, 0.5, fused))) : f;
            vec2 p = frame.xy + corner + facing * (r + out1);
            // (a corner may be square: out to its edge)
            p += facing * (out1 - drawn(p));
            p += facing * (out1 - drawn(p));
            rim = windowAt(p);
        } else {
            vec2 p = inside / box.zw * frame.zw;
            vec2 q = abs(p) - frame.zw + r;
            vec2 out2 = (min(q.x, q.y) > 0.0 ? normalize(q) : q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * sign(p);
            rim = windowAt(frame.xy + p + out2 * (f - drawn(frame.xy + p)));
        }
        color = mix(color, rim * mix(1.0, bubble.w, clamp(0.5 + f, 0.0, 1.0)), edge);
    }
    return color;
}

void main(void)
{
    float f = outline(vertex);
    // where this is in the frame the window drew, if the glass were as big
    vec2 at = bubble.x > 0.5 ? frame.xy + middle + vertex - box.xy : vertex;
    float d = drawn(at);
    vec2 g = slope(d, at);
    vec2 facing = slope(f, vertex);
    float cover = 1.0;
    // (inside glass that isn't joined to any other, it's surely this one's)
    if (nexts > 0 && (joined || f > -1.0) && !isMine(vertex)) {
        // over the glass next to it: that's drawn there; only this one's shadow falls between them
        cover = clamp(0.5 + f, 0.0, 1.0);
        if (bubble.x > 1.5 && f < 0.0) {
            // (and over what it splits off, away from the neck)
            cover = clamp(0.5 + ownShape(vertex), 0.0, 1.0) * (1.0 - smoothstep(0.0, 0.5, fused));
        }
        if (cover <= 0.0) {
            discard;
        }
        f = ownShape(vertex);
    }
    vec4 color = vec4(0.0);
    if (bubble.x < 0.5 || settled > 0.0) {
        // both px outside: where the frame's edge is, and which depth of it is to show here
        float show = mix(f, min(d, -hairline), smoothstep(hairline, 2.0 * hairline, -f));
        if (abs(show - d) > 0.01) {
            at += g / max(length(g), 1e-4) * (show - d);
        }
        color = windowAt(at);
    }
    if (bubble.x > 0.5 && settled < 1.0) {
        color = mix(bubbleAt(vertex, f, facing / max(length(facing), 1e-4)), color, settled);
    }
    color *= cover * opacity;
    color.rgb *= brightness;
    fragColor = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(color));
}
