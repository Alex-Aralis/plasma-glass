#version 140

#include "outline.glsl"
#include "colormanagement.glsl"

// The light on a Liquid Glass surface's rim (plasma-glass), drawn over the window: a thin line along the
// outline and a soft band inside it, as bright as the edge there faces the light. The light is a point beside
// the glass (or the pointer): brightest where the rim is nearest to it and turned to it, fainter along the
// edges leading away, and showing again, weaker, on the far side, where it leaves the glass. Right beside
// the light the rim is lit whichever way it faces. The liquid's waves lean the rim where they reach it, so
// they glint along it. It takes on some of the colour of what's behind the glass there, as light that has been
// through it would. Where that's bright a white rim wouldn't show, so there's a faint dark line inside it.

uniform sampler2D wavesUnit; // the liquid's surface: its slope (x, y) and the ripples' height (surface.frag)
uniform sampler2D frostUnit; // what's behind the glass, frosted
uniform vec2 size;         // the background's size, device px
uniform float opacity;
uniform vec4 rim;          // the line's width, the band's depth (device px); how bright each is, at most
uniform vec4 light;        // where the light is (device px from the background's top left), how high above the
                           // glass, and how far it is from the glass's nearest edge
uniform vec4 fall;         // px past that over which it fades to half; how much of it shows on the far side;
                           // how sharply it falls off as the rim turns away; how near the light lights all
uniform vec3 waves;        // what a wave's slope is multiplied by to lean the rim, its height to brighten it
                           // (0: no waves); how far in from the rim they're read

uniform vec3 behind;       // how much of the colour behind it the light takes on (0: it's white), how far in from the
                           // rim that's read; and how dark the line inside the rim is where it's bright there

in vec2 vertex; // device px from the background's top left

out vec4 fragColor;

// how bright an edge facing `facing` is with the light `away` px off in the direction `to`
float falling(vec2 to, float away, vec2 facing)
{
    float turned = max(dot(facing, to / sqrt(away * away + light.z * light.z)), 0.0);
    float past = max(away - light.w, 0.0) / fall.x;
    return pow(turned, fall.z) / (1.0 + past * past);
}

void main(void)
{
    float f = outline(vertex);
    vec2 g = slope(f, vertex);
    float d = max(-f, 0.0); // px inside the glass
    float cover = clamp(0.5 - f, 0.0, 1.0);
    if (cover <= 0.0 || d > rim.y * 5.0 || !isMine(vertex)) {
        discard;
    }

    // which way the edge faces
    vec2 facing = g / max(length(g), 1e-4);

    vec3 back = vec3(0.0);
    if (behind.x > 0.0 || behind.z > 0.0) {
        vec2 at = vertex - facing * max(behind.y - d, 0.0);
        back = texture(frostUnit, vec2(at.x / size.x, 1.0 - at.y / size.y)).rgb;
    }

    float glint = 0.0;
    if (waves.x > 0.0) {
        // the liquid ends a little in from the rim, along a shore that wanders: what comes up to it there leans
        // the rim here, taken over a patch about as wide as the shore is deep, or the light would break off
        // where the shore does
        vec2 along = vec2(-facing.y, facing.x);
        vec3 wave = vec3(0.0);
        for (int i = 0; i < 3; ++i) {
            for (int j = -2; j <= 2; ++j) {
                vec2 at = vertex - facing * max(waves.z * (0.8 + 0.6 * float(i)) - d, 0.0) + along * waves.z * 0.45 * float(j);
                wave += (3.0 - abs(float(j))) / 27.0 * texture(wavesUnit, vec2(at.x / size.x, 1.0 - at.y / size.y)).xyz;
            }
        }
        vec2 lean = -wave.xy * waves.x;
        lean /= 1.0 + length(lean);
        facing = normalize(facing + 0.8 * lean);
        float high = abs(wave.z) * waves.y;
        glint = 0.6 * length(lean) + 0.4 * high / (1.0 + high);
    }

    // on the side it comes from; and where it leaves, straight across the glass
    float away = distance(light.xy, vertex);
    float lit = falling(light.xy - vertex, away, facing);
    vec2 across = 2.0 * box.xy - light.xy;
    lit += fall.y * falling(across - vertex, distance(across, vertex), facing);
    lit = max(lit, exp(-away * away / (2.0 * fall.w * fall.w)));
    lit *= 1.0 + glint;

    float line = 1.0 - smoothstep(rim.x * 0.5, rim.x * 1.5, d);
    float band = exp(-d / rim.y);
    float alpha = clamp(line * rim.z * lit + band * rim.w * lit, 0.0, 0.95);
    // (there's no telling a colour in the dark)
    float most = max(max(back.r, back.g), back.b);
    vec3 colour = mix(vec3(1.0), back / max(most, 1e-3), behind.x * smoothstep(0.02, 0.25, most));
    // the dark line: beside the bright one, fading inwards
    float dark = behind.z * smoothstep(0.5, 0.95, dot(back, vec3(0.2126, 0.7152, 0.0722)))
        * smoothstep(rim.x * 0.5, rim.x * 1.5, d) * exp(-max(d - rim.x * 1.5, 0.0) / rim.x);

    fragColor = nitsToDestinationEncoding(sourceEncodingToNitsInDestinationColorspace(vec4(colour * alpha, alpha + dark * (1.0 - alpha)) * cover * opacity));
}
