/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "core/rect.h"
#include "glassmotion.h"
#include "glassoutline.h"
#include "glasssettings.h"
#include "opengl/glframebuffer.h"
#include "opengl/gltexture.h"
#include "opengl/glvertexbuffer.h"

#include <QVector2D>

#include <deque>
#include <functional>
#include <memory>
#include <optional>

namespace KWin
{

// plasma-glass: the liquid in a Liquid Glass window that asked for one over D-Bus (KRunner, Stir()): shallow
// water simulated on the GPU (shaders/fluid.frag), stirred while the window is busy and sloshing as it
// moves. It runs in two layers, as on real water long waves run faster than short ones: ripples, the short
// waves the busy push makes, and swell, the long ones the window's moves set sloshing.
struct LiquidGlassLayer
{
    std::unique_ptr<GLTexture> textures[2]; // each cell's height and its right and bottom faces' velocity, in turns
    std::unique_ptr<GLFramebuffer> framebuffers[2];
    int current = 0; // which texture holds the state now
};

struct LiquidGlassFluid
{
    LiquidGlassLayer ripples;
    LiquidGlassLayer swell;
    double time = 0; // s, monotonic: how far it has run
    double liveUntil = 0; // s: until then it runs and the window repaints (anything that stirs it extends this)
    LiquidGlassFollower x, y, width, height; // the glass's place and size, logical px
    // the busy push under way: when it began (s; -1: none), how long until the next (s), how long it takes
    // to push in (s), how fast it pushes in at its fastest (px/s; or how hard it presses), and where
    double pushStart = -1;
    double pushInterval = 0;
    double pushIn = 0;
    double pushStrength = 0;
    int pushSide = 0;
    double pushAt = 0; // px along the side
    quint32 pushes = 0; // how many so far: each one's jitter
    double breeze = 0; // how strong the breeze is now (0..1: it rises while busy, and dies down after)
    double born = 0; // s: when the liquid was poured, which the breeze's gusts count from
    // the glass's acceleration as each layer feels it (px/s^2): smoothed over about the time a wave as wide
    // as [Ripple] width takes to pass, so a quick jolt doesn't shake the liquid in short waves
    QVector2D ripplesAccel;
    QVector2D swellAccel;
};

// what a client asked for: whether its window is busy, and where the pushes land (side 0 left .. 3 bottom,
// px along it; -1: a third of the way)
struct LiquidGlassClient
{
    bool busy = false;
    int side = 0;
    double at = -1;
};

/// a click pressing on a glass's liquid: when the button went down and when it came up (s, the input events' own times;
/// -1: not yet, or no click), and where the pointer has been since (px in the glass, from its top left as it was
/// pressed, `origin`), and when: the press follows it while held, like a finger drawn through the liquid. It trails the
/// liquid's steps by `lag` s (-1: not measured yet), so it stays on the path the events have drawn; `seen`: the newest
/// event a frame has measured that by.
struct LiquidGlassClick
{
    double down = -1;
    double up = -1;
    QPointF origin;
    std::deque<std::pair<double, QPointF>> path;
    double lag = -1;
    double seen = -1;
};

/// The liquid's waves lean the glass: a fresh wave's steepest slope (the push's, which [Ripple] amplitude leans it by)
inline constexpr double s_liquidSteep = 0.5;

/// All of one glass's liquid
struct LiquidGlassPool
{
    std::unique_ptr<LiquidGlassFluid> fluid;
    /// its surface's slope at half size while it moves
    std::unique_ptr<GLTexture> wavesTexture;
    std::unique_ptr<GLFramebuffer> wavesFramebuffer;
    /// and on frosted glass (Light, Dark Frost), the background with the waves in it, for the blur to frost
    std::unique_ptr<GLTexture> underlayTexture;
    std::unique_ptr<GLFramebuffer> underlayFramebuffer;
    LiquidGlassClick click;
    double nudge = 0; // logical px: it's thrown that way (right: > 0), as if the glass came home from there; then 0 again
};

/// Runs the liquids, on the GPU
class GlassLiquid
{
public:
    explicit GlassLiquid(const GlassSettings &settings);
    bool works() const;

    /// where a glass is, logical px: `frame`, the window's, which the liquid fills; `drop`, where the glass is now,
    /// which is that but for a window on its way in or out: the drop's moves slosh it then, and it goes along with
    /// the drop, whose middle has the frame's `middle` in it, as what's in the window does
    struct Place
    {
        RectF frame;
        RectF drop;
        QPointF middle;
        BorderRadius corners;
        Rect background; // what the surface is drawn over
    };
    /// Runs the liquid in a Liquid Glass window on to `now`, and draws its surface into pool.wavesTexture. Returns how
    /// much of it to show (1 while it moves, less as it settles; 0: nothing drawn yet), or nothing once it's calm.
    std::optional<double> run(LiquidGlassPool &pool, const LiquidGlassClient *client, const Place &place, double now, GLVertexBuffer *vbo);

    /// Frosted glass: `background` with the waves beneath the frost, leaning what's behind by `lean` (nothing: it
    /// couldn't be drawn). `within`: where the background is in the window, logical px
    GLTexture *underlay(LiquidGlassPool &pool, GLTexture *background, const RectF &within, const QVector4D &look, float lean, double scale, GLVertexBuffer *vbo);

    double pointerInterval = 0.008; // s between the pointer's reports while it moves
    /// KWIN_LIQUID_GLASS_CLICK_LOG: the liquid the last click pressed on
    const LiquidGlassPool *logged = nullptr;
    static FILE *clickLog();

private:
    void step(LiquidGlassLayer &layer, const QSize &cells, double cell, double span, double maxStep, const std::function<void(double t, double dt)> &uniforms, GLVertexBuffer *vbo);
    double settleTime(const RectF &glass) const;

    const GlassSettings &m_settings;
    GlassPass m_fluid; // a step of one layer (shaders/fluid.frag)
    GlassPass m_surface; // and their surface (shaders/surface.frag)
    GlassPass m_underlay; // the waves beneath the frost (shaders/underlay.frag)
};

} // namespace KWin
