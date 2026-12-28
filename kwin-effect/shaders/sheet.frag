#version 140

#include "outline.glsl"
#include "colormanagement.glsl"

// A whole window as a sheet of Liquid Glass (plasma-glass): System Settings, a widget's settings. Unlike the popups, it
// knows nothing of glass: it paints itself, title bar and all, on the colour scheme's flat backgrounds ("papers"). Those
// turn into a tint on the frosted background here, and what's drawn on them stays as it is: text, icons, buttons'
// outlines, pictures.
//
// A pixel is paper if it's just one of those colours, or that darkened while the pixels next to it are the same (a page
// under a dialog is dimmed as a whole). Away from them it gets opaque as fast as its colour leaves the paper's, so the
// soft edges of letters and shadows have no seam.

uniform sampler2D windowUnit;
uniform mat4 windowMatrix; // from 0..1 across the window with its shadow to texture coordinates
uniform vec4 area;         // the window with its shadow: top left here, and its size in the texture (px)
uniform vec2 zoom;         // how big it's drawn (KWin scales a window as it opens and closes)
uniform vec3 papers[20];
uniform int paperCount;
uniform float tint;        // how opaque paper is
uniform vec4 lines;        // as in window.frag: the hairline: how bright and how wide (px); the glow: how bright, how deep
uniform vec2 shade;        // the shadow: how dark, how far it reaches (px)
uniform float opacity;
uniform float brightness;

in vec2 vertex;

out vec4 fragColor;

const float s_same = 1.6 / 255.0;  // colours this close are the same one
const float s_other = 22.0 / 255.0; // and this far from any paper it's something else
const float s_dimmest = 0.5;       // how far paper may be dimmed

vec4 windowAt(vec2 at)
{
    return texture(windowUnit, (windowMatrix * vec4(at / area.zw, 0.0, 1.0)).xy);
}

float apart(vec3 a, vec3 b)
{
    vec3 d = abs(a - b);
    return max(d.r, max(d.g, d.b));
}

// how far a colour is from being paper
float offPaper(vec3 color, bool dimmed)
{
    float off = 1.0;
    for (int i = 0; i < paperCount; ++i) {
        float dim = dimmed ? clamp(dot(color, papers[i]) / max(dot(papers[i], papers[i]), 1e-4), s_dimmest, 1.0) : 1.0;
        off = min(off, apart(color, papers[i] * dim));
        if (off <= s_same) {
            break; // (most of a window is one of the first few)
        }
    }
    return off;
}

vec4 onto(vec4 top, vec4 below)
{
    return top + below * (1.0 - top.a);
}

void main(void)
{
    float f = outline(vertex);
    vec4 color = vec4(0.0);
    float inside = clamp(0.5 - f, 0.0, 1.0);
    if (inside > 0.0) {
        vec2 at = (vertex - area.xy) / zoom;
        vec4 content = windowAt(at);
        vec3 plain = content.rgb / max(content.a, 1e-3);
        float off = offPaper(plain, false);
        if (off > s_same) {
            // is it even here? then it may be paper that's dimmed
            float uneven = 0.0;
            for (int i = 0; i < 4; ++i) {
                vec2 to = i < 2 ? vec2(float(i) * 2.0 - 1.0, 0.0) : vec2(0.0, float(i) * 2.0 - 5.0);
                uneven = max(uneven, apart(windowAt(at + to).rgb, content.rgb));
            }
            if (uneven < s_same) {
                off = min(off, offPaper(plain, true));
            }
        }
        // (KWin rounds the window's own corners off; the glass's may be less so)
        color = vec4(plain, 1.0) * mix(tint, 1.0, smoothstep(s_same, s_other, off)) * content.a;
        color = onto(color, vec4(papers[0] * tint, tint));
        float deep = max(-f, 0.0);
        float t = clamp((deep - lines.y) / lines.w, 0.0, 1.0);
        color = onto(vec4(lines.z * (1.0 - t) * (1.0 - t)), color);
        color = onto(vec4(lines.x * clamp(lines.y + 0.5 - deep, 0.0, 1.0)), color);
        color *= inside;
    }
    if (inside < 1.0 && shade.x > 0.0) {
        color.a += shade.x * pow(1.0 - clamp(f / shade.y, 0.0, 1.0), 2.4) * (1.0 - inside);
    }
    color *= opacity;
    color.rgb *= brightness;
    fragColor = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(color));
}
