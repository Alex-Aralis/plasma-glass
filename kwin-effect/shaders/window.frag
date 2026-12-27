#version 140

#include "outline.glsl"
#include "colormanagement.glsl"

// A Liquid Glass window (plasma-glass) on the frosted background: the glass, in the shape the effect gives it, and over
// that what's in the window.
//
// The window has drawn the style's own frame beneath its content (that's what shows where there's no effect): a tint, a
// hairline along the edge with a glow inside it, and a shadow around it, all by how deep a pixel is in the frame. The
// effect knows them (the style's liquidglassrc), so it takes the frame out from under the content and draws the glass
// itself, the same way but by how deep a pixel is inside the outline. So at rest it looks as the window drew it, and
// while the outline moves its edge goes along. The content stays where the window has it and is never bent; the outline
// cuts it off, and towards the top and bottom it fades, so a list that scrolls out under the edge isn't cut mid-letter.
//
// While it comes up as a bubble, or splits off the panel or the screen's side, and as it goes back, the glass is
// only part of the frame, or outside it; what's in the window grows with it and shows as it opens.

uniform sampler2D windowUnit;
uniform mat4 windowMatrix; // from 0..1 across the window with its shadow to texture coordinates
uniform vec4 area;         // the window with its shadow: top left and size
uniform vec4 frame;        // the frame the window drew: centre and half size, and its corners (the glass fills it,
uniform vec4 frameRadius;  // but while it's a bubble)
uniform vec4 lines;        // the hairline: how bright (0..1) and how wide (px); the glow inside it: how bright, how deep
uniform vec2 shade;        // the shadow: how dark, how far it reaches (px)
uniform float keep;        // how much of the content's alpha there may still be at the very top and bottom (1: all of it)
uniform vec4 bubble;       // whether it's one now (0, 1, or 2 if it splits off something); how much of what's in the window shows; how big that
                           // is; and how far it has opened (0..1)
uniform float settled;     // how nearly that's the window's own frame, coming home (0..1)
uniform vec2 middle;       // what of the window is in the bubble's middle, px from the frame's
uniform float hairline;    // how deep the frame's own edge is (px), a little more than the line
uniform bool joined;       // it runs together with the glass next to it now
uniform float opacity;
uniform float brightness;

in vec2 vertex;

out vec4 fragColor;

vec4 windowAt(vec2 at)
{
    return texture(windowUnit, (windowMatrix * vec4((at - area.xy) / area.zw, 0.0, 1.0)).xy);
}

// one premultiplied colour over another
vec4 onto(vec4 top, vec4 below)
{
    return top + below * (1.0 - top.a);
}

float glowAt(float deep)
{
    float t = clamp((deep - lines.y) / lines.w, 0.0, 1.0);
    return lines.z * (1.0 - t) * (1.0 - t);
}

// the glass `deep` px inside its edge
vec4 glassAt(float deep, vec4 tint)
{
    return onto(vec4(lines.x * clamp(lines.y + 0.5 - deep, 0.0, 1.0)), onto(vec4(glowAt(deep)), tint));
}

// its tint, as the window drew it: in the margin beside the content, halfway down (a header or footer may be tinted
// otherwise), on the side where nothing has been drawn over it
vec4 tintOfWindow(void)
{
    float in1 = 3.0 * hairline;
    vec2 low = area.xy + in1, high = area.xy + area.zw - in1; // (its edge may be past the screen's)
    vec4 left = windowAt(clamp(vec2(frame.x - frame.z + in1, frame.y), low, high));
    vec4 right = windowAt(clamp(vec2(frame.x + frame.z - in1, frame.y), low, high));
    float glow = glowAt(in1);
    return max((left.a <= right.a ? left : right) - glow, 0.0) / (1.0 - glow);
}

void main(void)
{
    float f = outline(vertex);
    bool splits = bubble.x > 1.5;
    // where this is in the window, and how far outside the frame that is
    vec2 at = frame.xy + middle + (vertex - box.xy) / bubble.z;
    float d = sdfRoundedBox(at, frame.xy, frame.zw, frameRadius);
    vec2 outwards = slope(d, at);
    float cover = 1.0;
    // (inside glass that isn't joined to any other, it's surely this one's)
    if (nexts > 0 && (joined || f > -1.0) && !isMine(vertex)) {
        // over the glass next to it: that's drawn there; only this one's shadow falls between them
        cover = clamp(0.5 + f, 0.0, 1.0);
        if (splits && f < 0.0) {
            // (and over what it splits off, away from the neck)
            cover = clamp(0.5 + ownShape(vertex), 0.0, 1.0) * (1.0 - smoothstep(0.0, 0.5, fused));
        }
        if (cover <= 0.0) {
            discard;
        }
        f = ownShape(vertex);
    }

    vec4 color = vec4(0.0);
    float inside = clamp(0.5 - f, 0.0, 1.0);
    if (inside > 0.0) {
        vec4 tint = tintOfWindow();
        vec4 glass = glassAt(-f, tint);
        // the content, but for the frame's own edge: what's just inside that goes on to the glass's
        float shows = 1.0;
        if (settled < 1.0) {
            // (fading towards the bubble's edge while that cuts through it; none of it is in its neck)
            float in1 = splits ? min(-f, -ownShape(vertex)) : -f;
            float clear = smoothstep(hairline, 2.0 * hairline, -d) * smoothstep(0.0, hairline * (1.0 + 40.0 * (1.0 - bubble.w)), in1 - hairline);
            shows = mix(bubble.y * clear, 1.0, settled);
        }
        if (shows > 0.0) {
            if (d > -hairline) {
                at -= outwards / max(length(outwards), 1e-4) * (d + hairline);
                d = -hairline;
            }
            vec4 content = windowAt(at);
            vec4 under = glassAt(-d, tint);
            float bare = (1.0 - content.a) / max(1.0 - under.a, 0.02); // how much of the frame shows through it
            content -= bare * under;
            // (what covers no more than a header's tint does may stay)
            float deep = min(frame.w - abs(at.y - frame.y), box.w - abs(vertex.y - box.y));
            // (longer and all the way while the outline still cuts through it)
            float edge = mix(keep * settled, 1.0, smoothstep(hairline, mix(14.0, 5.0, settled) * hairline, deep));
            shows *= min(1.0, edge / max(content.a, 1e-3));
            glass = content * shows + (1.0 - content.a * shows) * glass;
        }
        color = glass * inside;
    }
    if (inside < 1.0 && shade.x > 0.0) {
        // what it splits off gets no shadow of it: that fades along the neck
        float away = splits && f > 0.0 ? mix(f, max(f, ownShape(vertex)), smoothstep(0.0, 3.0, f) * (1.0 - smoothstep(0.0, 0.5, fused))) : f;
        // (and a drop has little of it yet)
        float dark = shade.x * pow(1.0 - clamp(away / shade.y, 0.0, 1.0), 2.4) * mix(bubble.w, 1.0, settled);
        color.a += dark * (1.0 - inside);
    }
    color *= cover * opacity;
    color.rgb *= brightness;
    fragColor = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(color));
}
