// The outline of a Liquid Glass surface (plasma-glass): pasted into the shaders that draw it
// (onscreen_bevel.frag, rim.frag, window.frag) by glassShader(), so they agree to the pixel. All in device px
// from the top left of the background the effect took.
//
// Its corners are softer than quarter circles: the edge starts to turn earlier and bends more and more towards
// the corner's middle (|x|^n + |y|^n, n about 3.7), so light runs round them without a break. While the glass
// moves its edges trail behind, their middles more than their ends, as a drop's skin does; and two popups close
// together join through a neck. A window that splits off the panel, or off the screen's side, is joined to that by
// one too, until it pinches off; that neck is the window's to draw, and the panel only ever draws its own outline.

#include "sdf.glsl"

uniform vec4 box;          // the glass: centre and half size (past the screen's edge where it meets it)
uniform vec4 cornerRadius; // as the style draws them: top left, top right, bottom left, bottom right
uniform float soft;        // how soft the corners are: 0 as the style draws them, 1 all the way
uniform vec4 pull;         // how far out each edge has been pulled: left, top, right, bottom
uniform vec4 bulge;        // and how much further its middle has
uniform int nexts;         // the glass next to it: how many, and theirs of the same
uniform vec4 nextBox[3];
uniform vec4 nextRadius[3];
uniform vec4 nextPull[3];
uniform vec4 nextBulge[3];
uniform vec4 neck[3];      // from how far apart they pull together, along the middle of the neck; where that
                           // is; how soon it falls off to its sides; and 1 if they're side by side (0: one above the other)
uniform vec2 ends[3];      // how much room there is for its foot past the sides of the one that splits off: to the left or
                           // above, and to the right or below
uniform vec3 level;        // half as far as they pull together as much as in its middle, before it falls off
uniform vec3 share;        // px to tell whose a pixel halfway between is
uniform vec3 over;         // 1: this glass splits off that one; 2: that one splits off this; 0: neither. Below 0 if
                           // what it splits off is to the left or above

float fused = 0.0;         // how much of a neck there is here, to what it splits off (0..1): outline() works it out

// px outside a box with soft corners
float softBox(vec2 p, vec2 extents, vec4 radius)
{
    float r = p.x > 0.0 ? (p.y < 0.0 ? radius.y : radius.w) : (p.y < 0.0 ? radius.x : radius.z);
    // how far along the edges the corner reaches, and how far in from both its middle lies: at soft 0 a
    // quarter circle's; where the glass is too thin for that reach, it's rounder and lies as far in, but never
    // further than a circle's (n 2): past that the panel's ends came to a point
    float reach = min(r * (1.0 + 1.15 * soft), min(extents.x, extents.y));
    vec2 q = abs(p) - extents + reach;
    if (reach < 0.01 || min(q.x, q.y) <= 0.0) {
        return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - reach;
    }
    float n = -0.693147 / log(1.0 - min(r * (0.292893 + 0.05 * soft) / reach, 0.292893));
    float l = pow(pow(q.x, n) + pow(q.y, n), 1.0 / n);
    // l isn't a distance: how fast it grows, near the edge
    float grows = length(pow(q / l, vec2(n - 1.0)));
    return (l - reach) / mix(1.0, grows, min(l / reach, 1.0));
}

// Where a point is from a glass's middle, with its edges put back to where they were before they were pulled
vec2 unpulled(vec2 at, vec4 around, vec4 pulled, vec4 bulged)
{
    vec2 p = at - around.xy;
    vec2 t = clamp(p / around.zw, -1.0, 1.0);
    vec4 out4 = pulled + bulged * (1.0 - vec4(t.y, t.x, t.y, t.x) * vec4(t.y, t.x, t.y, t.x));
    return p - t * t * vec2(p.x > 0.0 ? out4.z : -out4.x, p.y > 0.0 ? out4.w : -out4.y);
}

// px outside one glass, on its own
float glassShape(vec2 at, vec4 around, vec4 radius, vec4 pulled, vec4 bulged)
{
    return softBox(unpulled(at, around, pulled, bulged), around.zw, radius);
}

float ownShape(vec2 at)
{
    return glassShape(at, box, cornerRadius, pull, bulge);
}

float nextShape(int i, vec2 at)
{
    return glassShape(at, nextBox[i], nextRadius[i], nextPull[i], nextBulge[i]);
}

// How much of the neck to what a glass splits off there is at `at`: they join between that one's near edge and the
// glass's own, not round the back of either (a thin glass would swell on its far side too)
float neckHere(int i, vec2 at)
{
    bool ours = abs(over[i]) > 1.5; // (this one is the source)
    vec4 source = ours ? box : nextBox[i], drop = ours ? nextBox[i] : box;
    bool sideways = neck[i].w > 0.5;
    // both px past the near edge: x: into the source, y: into the drop; and half as deep as each is
    vec2 deep = sideways ? vec2(source.z, drop.z) : vec2(source.w, drop.w);
    vec2 past = sign(over[i]) * (sideways ? vec2(at.x - source.x, drop.x - at.x) : vec2(at.y - source.y, drop.y - at.y)) + deep;
    vec2 here = 1.0 - smoothstep(vec2(0.0, 0.5) * deep, vec2(0.6, 2.0) * deep, past);
    return here.x * here.y;
}

// px outside the farthest a neck may flare out, that pulls together from k apart here: near the end of the panel, or of
// the screen, only as far as there's room for its foot (ends), and with none the side of the glass that splits off goes
// straight on into the source. With room enough it's nowhere farther in than the neck itself. `source`: px outside that
float inRoom(int i, vec2 at, float k, float source)
{
    bool ours = abs(over[i]) > 1.5;
    vec4 drop = ours ? nextBox[i] : box;
    vec2 p = ours ? unpulled(at, drop, nextPull[i], nextBulge[i]) : unpulled(at, drop, pull, bulge);
    vec2 along = neck[i].w > 0.5 ? vec2(p.y, drop.w) : vec2(p.x, drop.z);
    float side = abs(along.x) - along.y;
    // the smaller of the two, but without a kink where the one takes over from the other
    float foot = k * pow(1.0 + pow(k / max(along.x < 0.0 ? ends[i].x : ends[i].y, 0.01), 4.0), -0.25);
    float h = max(foot - abs(side - source), 0.0) / foot;
    return min(side, source) - h * h * foot * 0.25;
}

// px outside the glass, with what it's joined to
float outline(vec2 at)
{
    float own = ownShape(at), f = own;
    for (int i = 0; i < nexts; ++i) {
        float across = max(abs((neck[i].w > 0.5 ? at.y : at.x) - neck[i].y) - level[i], 0.0) / max(neck[i].z, 1.0);
        float k = neck[i].x * exp(-across * across);
        if (over[i] != 0.0) {
            k *= neckHere(i, at);
        }
        if (k > 0.01) {
            float next = nextShape(i, at);
            float h = max(k - abs(f - next), 0.0) / k;
            float joined = min(f, next) - h * h * k * 0.25;
            if (over[i] != 0.0) {
                joined = max(joined, min(min(f, next), inRoom(i, at, k, abs(over[i]) > 1.5 ? own : next)));
                fused = max(fused, h);
            }
            f = joined;
        }
    }
    return f;
}

// Which way f, a distance worked out at p for every pixel, grows, and how fast: from the pixels beside this one,
// as working it out four more times would cost far more
vec2 slope(float f, vec2 p)
{
    return dFdx(f) * dFdx(p) / max(dot(dFdx(p), dFdx(p)), 1e-6) + dFdy(f) * dFdy(p) / max(dot(dFdy(p), dFdy(p)), 1e-6);
}

// Each of two joined glasses draws what's nearer to it. Halfway they'd both be as near, so one gives way. But of a
// glass and the one it splits off, that one draws what's inside its own outline, and the other all the rest. (After
// outline().)
bool isMine(vec2 at)
{
    float f = nexts > 0 ? ownShape(at) : 0.0;
    for (int i = 0; i < nexts; ++i) {
        if (abs(over[i]) > 1.5) {
            if (f > 0.0 && fused > 0.02) {
                return false;
            }
        } else if (over[i] != 0.0) {
            if (nextShape(i, at) <= 0.0) {
                return false;
            }
        } else if (f >= nextShape(i, at) + share[i]) {
            return false;
        }
    }
    return true;
}
