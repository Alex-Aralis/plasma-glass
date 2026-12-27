/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glassliquid.h"

#include "effect/effecthandler.h"
#include "glasslogging.h"
#include "opengl/eglcontext.h"
#include "opengl/glshadermanager.h"

#include <QMatrix4x4>

#include <cmath>
#include <cstdlib>
#include <vector>

namespace KWin
{

// The liquid's waves lean the glass too: a fresh wave's steepest slope as far as the bevel at its edge
// (plasma-glassrc's [Ripple] amplitude, 1), and where a wave leans it fully, its colours part by a little
// more than the bevel's ([Ripple] aberration, logical px each way). KWIN_LIQUID_GLASS_RIPPLE=scale[,dispersion]
// overrides both (scale 0: no waves).
//
// The liquid (shaders/fluid.frag): ripples on cells this many logical px across, swell (the long waves
// that slosh) on cells this big; a fresh wave's steepest slope (the push's), which [Ripple] amplitude
// leans the glass by; the sponge along the rim that takes up the ripples [Ripple] reflection doesn't send
// back (px wide); how fast the level settles back after a moving rim (1/s); how strongly a window's moves
// slosh the swell and stir the ripples, at [Ripple] momentum 1 (as if the liquid were that much deeper:
// a change of speed of 1000 px/s sloshes the swell about as far as a push's wave leans the glass); and how
// fast the followers of the window's place and size take up its moves (Hz: its pointer's 60 Hz steps
// smoothed into a change of speed over about 0.15 s).
static constexpr double s_ripplesCell = 3;
static constexpr double s_swellCell = 8;
static constexpr double s_pushSlope = 0.8;
static constexpr double s_liquidRim = 32;
static constexpr double s_liquidLevel = 1.0 / 3.0;
static constexpr double s_swellMomentum = 30;
static constexpr double s_ripplesMomentum = 0.15;
static constexpr double s_liquidFollow = 3;
// Over its last second (s) it fades out, so nothing is left standing when it stops
static constexpr double s_liquidFade = 1;
// A dragged click's press is a finger too: under it the surface is pushed down to the dent its pressure holds at
// rest, taking up this many s (the pressure alone digs it only as fast as the liquid flows away, about 30 ms at
// the user's wave speed, so the dent trailed a press faster than the waves: 31 px behind at 1000 px/s), and the
// liquid it pushes down goes out to a ring round it, as the wake (fluid.frag)
static constexpr double s_clickFinger = 0.004;

GlassLiquid::GlassLiquid(const GlassSettings &settings)
    : m_settings(settings)
{
    const QString vertex = QStringLiteral("vertex.vert");
    if (!m_fluid.load(vertex, QStringLiteral("fluid.frag")) || !m_surface.load(vertex, QStringLiteral("surface.frag"))) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load the Liquid Glass fluid shaders";
    }
    if (!m_underlay.load(vertex, QStringLiteral("underlay.frag"))) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load the Liquid Glass underlay shader";
    }
}

bool GlassLiquid::works() const
{
    return m_fluid && m_surface;
}

// KWIN_LIQUID_GLASS_CLICK_LOG=dir, for tools/liquid: clicks' presses logged to dir/log (the pointer's path, the
// tuning, each liquid step's press as fluid.frag gets it), and each frame a click presses on, its glass and its
// ripples read back from the GPU into dir/N.f32 (a height per cell, row by row from the top); unset, nothing is
// written or read back
FILE *GlassLiquid::clickLog()
{
    static FILE *log = [] {
        const QByteArray dir = qgetenv("KWIN_LIQUID_GLASS_CLICK_LOG");
        return dir.isEmpty() ? nullptr : fopen((dir + "/log").constData(), "w");
    }();
    return log;
}

// 0..1, the same for the same n
static double hash01(quint32 n)
{
    n ^= n >> 16;
    n *= 0x7feb352dU;
    n ^= n >> 15;
    n *= 0x846ca68bU;
    n ^= n >> 16;
    return n / 4294967296.0;
}

// how long the ripples take to settle after the last push, till there's nothing left of them to see: they fade with
// time, and lose what the rim doesn't send back each time they reach it. On thin glass that's mostly the long
// sides, over and over: the panel's are gone after 1.5 s, where its length would have them run for 15. (Till they've
// fallen to e^-3, and a second more, over which they fade out: about when tools/liquid's model has them under 2%
// of the foil, on the panel, KRunner, a notification and the launcher.)
double GlassLiquid::settleTime(const RectF &glass) const
{
    const GlassSettings::Liquid &liquid = m_settings.liquid;
    const double crossings = liquid.speed * (1 / std::max(glass.width(), 10.0) + 1 / std::max(glass.height(), 10.0));
    const double ripples = 1 / liquid.damping - std::log(std::max(liquid.reflection, 0.02)) * crossings;
    return std::min(3 / ripples + s_liquidFade, 15.0);
}

// Runs a layer of the liquid on for span s, in even steps of at most maxStep s; uniforms(t, dt) sets the
// fluid pass's uniforms for the step from t s into the span. The layer grows to hold `cells` (keeping
// what's in it) and starts at rest.
void GlassLiquid::step(LiquidGlassLayer &layer, const QSize &cells, double cell, double span, double maxStep, const std::function<void(double t, double dt)> &uniforms, GLVertexBuffer *vbo)
{
    std::unique_ptr<GLTexture> kept;
    GLTexture *source = layer.textures[layer.current].get();
    if (!source || source->width() < cells.width() || source->height() < cells.height()) {
        // a larger pair of textures (in steps of 16 cells), the first step reading the old state (fluid.frag
        // takes cells past it as dry)
        const auto room = [](int need, int have) {
            return (std::max(need, have) + 15) / 16 * 16;
        };
        const QSize size(room(cells.width(), source ? source->width() : 0), room(cells.height(), source ? source->height() : 0));
        kept = std::move(layer.textures[layer.current]);
        layer = LiquidGlassLayer();
        for (int i = 0; i < 2; ++i) {
            layer.textures[i] = GLTexture::allocate(GL_RGBA32F, size);
            if (!layer.textures[i]) {
                qCWarning(KWIN_LIQUIDGLASS) << "Failed to allocate the Liquid Glass fluid";
                layer = LiquidGlassLayer();
                return;
            }
            layer.textures[i]->setFilter(GL_LINEAR); // surface.frag samples it smoothly (fluid.frag fetches texels)
            layer.textures[i]->setWrapMode(GL_CLAMP_TO_EDGE);
            layer.framebuffers[i] = std::make_unique<GLFramebuffer>(layer.textures[i].get());
            if (!layer.framebuffers[i]->valid()) {
                layer = LiquidGlassLayer();
                return;
            }
        }
        layer.current = 1; // the first step writes the other one
        source = kept.get();
        if (!source) {
            source = layer.textures[1].get();
            GLFramebuffer::pushFramebuffer(layer.framebuffers[1].get());
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            GLFramebuffer::popFramebuffer();
        }
    }

    const int steps = std::max(1, int(std::ceil(span / maxStep)));
    const double dt = span / steps;
    glActiveTexture(GL_TEXTURE0);
    ShaderManager::instance()->pushShader(m_fluid.shader());
    m_fluid.set("cell", float(cell));
    for (int i = 0; i < steps; ++i) {
        uniforms(i * dt, dt);
        const int next = 1 - layer.current;
        source->bind();
        GLFramebuffer::pushFramebuffer(layer.framebuffers[next].get());
        vbo->draw(GL_TRIANGLES, 0, 6);
        GLFramebuffer::popFramebuffer();
        source->unbind();
        layer.current = next;
        source = layer.textures[next].get();
    }
    ShaderManager::instance()->popShader();
}

std::optional<double> GlassLiquid::run(LiquidGlassPool &pool, const LiquidGlassClient *client, const Place &place, double frameTime, GLVertexBuffer *vbo)
{
    const RectF &glass = place.frame, &drop = place.drop;
    const QPointF &middle = place.middle;
    const Rect &background = place.background;
    const GlassSettings::Liquid &liquid = m_settings.liquid;
    // a window whose client asked for the liquid (Stir()) gets the busy pushes; every Liquid Glass surface the
    // clicks' presses, and the sloshing as it moves or grows (a popup coming up, the panel docking)
    const bool busy = client && client->busy;
    const double momentum = liquid.momentum;
    // it renders into float textures: desktop OpenGL. And with animations off it keeps still
    if (effects->animationTimeFactor() <= 0) {
        pool.fluid.reset();
        pool.click.down = -1;
        return std::nullopt;
    }
    if (!works() || EglContext::currentContext()->isOpenGLES() || glass.isEmpty()) {
        return std::nullopt;
    }
    const bool fresh = !pool.fluid;
    if (fresh) {
        pool.fluid = std::make_unique<LiquidGlassFluid>();
    }
    LiquidGlassFluid &f = *pool.fluid;
    const double now = std::max(frameTime, f.time);
    if (fresh) {
        f.time = now;
        f.born = now;
    }
    // where the glass is now, for the followers to take up
    LiquidGlassFollower *const followers[] = {&f.x, &f.y, &f.width, &f.height};
    const double measured[] = {drop.x(), drop.y(), drop.width(), drop.height()};
    bool moving = false;
    for (int i = 0; i < 4; ++i) {
        if (fresh) {
            followers[i]->x = measured[i];
        }
        if (i == 0) {
            followers[i]->x += std::exchange(pool.nudge, 0.0);
        }
        followers[i]->target = measured[i];
        moving = moving || std::abs(followers[i]->x - followers[i]->target) > 0.05 || std::abs(followers[i]->v) > 0.5;
    }
    const double settle = settleTime(glass);
    if (busy || f.pushStart >= 0) {
        f.liveUntil = std::max(f.liveUntil, now + settle);
    }
    // A click presses on the liquid where it landed while the button is held, easing in and out over the time
    // a wave as wide as the press takes to pass: a dimple under the pointer that rings out as it's pressed,
    // and again as it's let go. The waves run on until they've settled.
    const double clickIn = std::clamp(liquid.clickWidth / (0.38 * liquid.speed), 0.04, 0.5);
    if (pool.click.down >= 0) {
        const double pressed = pool.click.up >= 0 ? pool.click.up + clickIn : now;
        f.liveUntil = std::max(f.liveUntil, std::max(pressed, now) + settle);
        if (pool.click.up >= 0 && f.time - std::max(pool.click.lag, 0.0) > pool.click.up + clickIn) {
            pool.click.down = -1; // let go: the press is over
        }
    }
    if (moving && momentum > 0) {
        // the swell settles as fast as it's damped; a move only stirs the ripples a little, so they're out of
        // sight sooner than after a push
        f.liveUntil = std::max(f.liveUntil, now + std::min(std::max(3 * liquid.sloshDamping, 0.4 * settle), 15.0));
    }
    if (now >= f.liveUntil) {
        // calm: let go of the layers until something stirs it again
        f.ripples = LiquidGlassLayer();
        f.swell = LiquidGlassLayer();
        for (LiquidGlassFollower *follower : followers) {
            follower->x = follower->target;
            follower->v = 0;
        }
        f.breeze = 0;
        f.ripplesAccel = QVector2D();
        f.swellAccel = QVector2D();
        f.time = now;
        return std::nullopt;
    }

    const double span = std::min(now - f.time, 0.1); // after a stall, carry on from now
    const double start = now - span;
    // A held click's press trails the steps by its lag: they run on to when this frame is due on screen,
    // ahead of the newest pointer event by the compositor's own latency and up to one of the mouse's report
    // intervals, and past that event the press could only wait there for the next one and then jump: a stop
    // and a jump every frame, a row of dimples along a drag. Whenever the steps would run past the newest
    // event, the lag rises at once to 2 ms more than that (each rise slows the press for a frame, so not in
    // little steps), and otherwise it falls back slowly (the press moving 2% faster than the pointer did as
    // it catches up), not below it; it never rises by more than the steps run, which would take the press
    // back along the path. Measured first as the button goes down, before the pointer has moved, it allows
    // for one of its reports' wait too, so the drag's first events don't come later than it does. The press
    // trails the cursor on screen by a report interval and 2 ms at most.
    double lagFrom = 0;
    double lagTo = 0;
    if (pool.click.down >= 0) {
        auto &click = pool.click;
        const double newest = click.path.back().first;
        if (click.lag < 0) {
            click.lag = std::max(0.0, now - newest) + pointerInterval + 0.002;
        }
        lagFrom = lagTo = click.lag;
        if (newest > click.seen && span > 0) {
            const double need = now - newest;
            lagTo = need > lagFrom ? std::min(need + 0.002, lagFrom + span) : std::max(need, lagFrom - 0.02 * span);
            click.seen = newest;
        }
        click.lag = lagTo;
    }
    const double omega = 2 * M_PI * s_liquidFollow;
    const QVector4D cornerRadii = place.corners.toVector();
    QMatrix4x4 projection;
    projection.ortho(QRectF(0.0, 0.0, background.width(), background.height()));

    // The busy push: while the client is busy, a stretch of one side pushes in (over the time a wave as
    // wide as [Ripple] width takes to pass) and eases back out over the rest of the interval, as far as it
    // came in; or, pressing, a press on the surface there, let go once it's in. Jitter: no two alike.
    const auto startPush = [&](double t) {
        ++f.pushes;
        const auto jit = [&](int k) {
            return liquid.jitter * (hash01(f.pushes * 4 + k) - 0.5);
        };
        f.pushStart = t;
        f.pushInterval = liquid.interval * (1 + jit(0));
        const double width = liquid.width * (1 + 0.8 * jit(1));
        f.pushIn = std::clamp(width / (0.38 * liquid.speed), 0.04, 0.8 * f.pushInterval);
        const double strength = std::max(0.0, 1 + 1.2 * jit(2));
        f.pushSide = client->side;
        const double length = f.pushSide < 2 ? glass.height() : glass.width();
        f.pushAt = std::clamp((client->at >= 0 ? client->at : length / 3) + 0.4 * length * jit(3), 1.0, std::max(1.0, length - 1));
        const double c2 = liquid.speed * liquid.speed;
        // pushing in at this speed at its fastest makes a wave whose steepest slope is s_pushSlope (in a
        // straight channel; it spreads and loses some on its way across); pressing down by about the wave's
        // width does about as much
        f.pushStrength = strength * (liquid.press ? 0.8 * c2 * width : s_pushSlope * c2 * f.pushIn / M_PI);
    };
    const auto pushAt = [&](double t, QVector4D *push, QVector4D *press) {
        if (f.pushStart >= 0 && t >= f.pushStart + f.pushInterval) {
            const double next = f.pushStart + f.pushInterval;
            f.pushStart = -1;
            if (busy) {
                startPush(next); // on the beat
            }
        }
        if (f.pushStart < 0 && busy) {
            startPush(t);
        }
        *push = QVector4D(-1, 0, 0, 0);
        *press = QVector4D(0, 0, 1, 0);
        if (f.pushStart < 0) {
            return;
        }
        const double tc = t - f.pushStart;
        if (liquid.press) {
            const double radius = liquid.width;
            const double inset = radius + 6;
            const QPointF centres[] = {{inset, f.pushAt}, {glass.width() - inset, f.pushAt}, {f.pushAt, inset}, {f.pushAt, glass.height() - inset}};
            const double in = tc < f.pushIn ? std::sin(M_PI * tc / f.pushIn) : 0;
            *press = QVector4D(centres[f.pushSide].x(), centres[f.pushSide].y(), radius, f.pushStrength * in * in);
            return;
        }
        const double rest = f.pushInterval - f.pushIn;
        const double speed = tc < f.pushIn ? f.pushStrength * std::sin(M_PI * tc / f.pushIn)
                                           : -f.pushStrength * f.pushIn / rest * std::sin(M_PI * (tc - f.pushIn) / rest);
        *push = QVector4D(f.pushSide, f.pushAt, liquid.strike / 2, speed);
    };

    // the click's press at time t (s): as the busy press, it presses down by about its width at full strength,
    // as the pointer was its lag before
    const auto clickAt = [&](double step) {
        const double t = step - (lagFrom + (lagTo - lagFrom) * (span > 0 ? (step - start) / span : 1));
        if (pool.click.down < 0 || t < pool.click.down) {
            return QVector4D(0, 0, 1, 0);
        }
        const auto ease = [&](double x) {
            const double s = std::sin(0.5 * M_PI * std::clamp(x / clickIn, 0.0, 1.0));
            return s * s;
        };
        double level = ease(t - pool.click.down);
        if (pool.click.up >= 0) {
            level *= 1 - ease(t - pool.click.up);
        }
        // where the pointer was then, between the two samples either side (held at the last one after it)
        const auto &path = pool.click.path;
        QPointF at = path.back().second;
        if (t <= path.front().first) {
            at = path.front().second;
        } else {
            for (size_t i = 1; i < path.size(); ++i) {
                if (path[i].first >= t) {
                    const double f = (t - path[i - 1].first) / std::max(path[i].first - path[i - 1].first, 1e-6);
                    at = path[i - 1].second + (path[i].second - path[i - 1].second) * f;
                    break;
                }
            }
        }
        const double pressure = liquid.click * 0.8 * liquid.speed * liquid.speed * liquid.clickWidth;
        return QVector4D(at.x(), at.y(), liquid.clickWidth, pressure * level);
    };

    // what the glass's moves do over a step from t s into the span: the liquid is pushed against the
    // acceleration of the glass (scaled by gain): of its centre as it grows, so the dropdown unfolding
    // sloshes it too; as it shrinks, only of the move both its edges share, since the part of the glass
    // that's left doesn't move as an edge comes in (the dropdown folding away pushed the liquid in the bar
    // that was left as hard as unfolding, and it rocked across the bar). Each layer feels it smoothed over
    // `smoothing` s: a jolt over that long sends off a wave about as wide as the push's, while one the
    // window takes in steps (a dropdown that unfolds in batches, a pointer's 60 Hz) doesn't shake the liquid
    // in short waves.
    const auto carried = [](double place, double size) {
        if (size >= 0) {
            return place + 0.5 * size;
        }
        const double far = place + size; // the far edge's speed
        return place * far <= 0 ? 0.0 : place > 0 ? std::min(place, far) : std::max(place, far);
    };
    const auto moves = [&](double t, double dt, double gain, QVector2D &felt, double smoothing) {
        const auto change = [&](const LiquidGlassFollower &place, const LiquidGlassFollower &size) {
            double p0, p1, s0, s1;
            followerAt(place, t, omega, &p0);
            followerAt(place, t + dt, omega, &p1);
            followerAt(size, t, omega, &s0);
            followerAt(size, t + dt, omega, &s1);
            return (carried(p1, s1) - carried(p0, s0)) / dt;
        };
        const QVector2D now(change(f.x, f.width), change(f.y, f.height));
        felt += (now - felt) * float(1 - std::exp(-dt / smoothing));
        m_fluid.set("accel", -float(gain) * felt);
    };
    // the liquid's edge: in from the rim by as much as it wanders, so it stays inside; and its floor; both
    // shaped their own way for each window
    const double seed = std::fmod(f.born * 0.6180339887, 1.0) * 97;
    // on thin glass (the panel) the shore keeps closer to the rim and the sponge along it is narrower, so
    // waves still run along its middle (both as they were on glass 69 px across and more, as KRunner's)
    const double across = std::min(glass.width(), glass.height());
    const double shoreIn = std::min(liquid.shore, 0.12 * across);
    const double rimWidth = std::clamp(0.5 * across - 2, 4.0, s_liquidRim);
    const QVector4D shore(shoreIn, shoreIn, liquid.shoreScale, seed);
    const QVector3D bed(liquid.floor, liquid.floorScale, seed * 1.37 + 5);
    // where the floor is deepest, waves run sqrt(1 + floor) times as fast: the steps get as much shorter
    const double fastest = std::sqrt(1 + liquid.floor);
    const auto common = [&]() {
        m_fluid.set("modelViewProjectionMatrix", projection);
        m_fluid.set("glass", QVector2D(glass.width(), glass.height()));
        m_fluid.set("corners", cornerRadii);
        m_fluid.set("shore", shore);
        m_fluid.set("bed", bed);
    };
    // the time it takes to push in, which the momentum's waves are smoothed over too
    const double pushTime = std::clamp(liquid.width / (0.38 * liquid.speed), 0.04, 1.5);

    if (span > 0) {
        // ripples: slow and short, pushed while busy, kept from the rim by the sponge
        const double c = liquid.speed;
        const double sponge = 3 * c * -std::log(std::max(liquid.reflection, 0.02)) / rimWidth;
        step(f.ripples, QSize(int(std::ceil(glass.width() / s_ripplesCell)) + 3, int(std::ceil(glass.height() / s_ripplesCell)) + 3), s_ripplesCell, span,
                   0.5 * s_ripplesCell / (c * fastest), [&](double t, double dt) {
                       common();
                       QVector4D push, press;
                       pushAt(start + t + dt / 2, &push, &press);
                       m_fluid.set("push", push);
                       m_fluid.set("press", press);
                       const QVector4D click = clickAt(start + t + dt / 2);
                       m_fluid.set("click", click);
                       // the finger only as the press outruns the waves (slower, the pressure keeps up by itself,
                       // and the finger would soak up the ring a click sends off as it's pressed)
                       const QVector4D before = clickAt(start + t + dt / 2 - 0.02);
                       const double pressSpeed = click.w() > 0 && before.w() > 0 ? std::hypot(click.x() - before.x(), click.y() - before.y()) / 0.02 : 0;
                       const double outrun = smoothStep(0.5 * c, 1.5 * c, pressSpeed);
                       const float finger = outrun * (1 - std::exp(-dt / s_clickFinger));
                       m_fluid.set("clickFinger", finger);
                       if (clickLog() && &pool == logged) {
                           fprintf(clickLog(), "step %.6f %.6f %.3f %.3f %.3f %.3f %.6f\n", start + t + dt / 2, dt, click.x(), click.y(), click.z(), click.w(), finger);
                       }
                       moves(t, dt, s_ripplesMomentum * momentum, f.ripplesAccel, pushTime);
                       // gusts about chopScale across, coming and going as fast as a wave crosses half of one,
                       // pressing hard enough that the waves they raise lean the glass a little
                       const double gusts = liquid.chopScale;
                       m_fluid.set("breeze", QVector3D(0.2 * liquid.chop * f.breeze * c * c * gusts, gusts, (start + t - f.born) * 0.5 * c / gusts));
                       m_fluid.set("timing", QVector4D(dt, c * c, 10 * s_ripplesCell * s_ripplesCell / (M_PI * M_PI), s_liquidLevel));
                       m_fluid.set("damping", QVector4D(2 / liquid.damping, 2 / liquid.damping, sponge, rimWidth));
                   }, vbo);
        // swell: fast and long, sloshed by the window's moves, every bit of it sent back by the rim. Across a
        // thin glass it fades in as few of its rocks as along it: each way, as much faster than sloshDamping
        // (the long side's) as the glass is shorter that way. A slosh across the collapsed KRunner (70 px)
        // rocked every 0.4 s at the user's slosh speed, and for the 1.2 s their damping took the bar
        // flickered after each fold; the panel, tooltips and the like rocked the same across their thickness.
        const double cs = liquid.sloshSpeed;
        const double longSide = std::max(glass.width(), glass.height());
        const QVector2D sloshFade(2 / liquid.sloshDamping * longSide / glass.width(), 2 / liquid.sloshDamping * longSide / glass.height());
        if (momentum > 0) {
            step(f.swell, QSize(int(std::ceil(glass.width() / s_swellCell)) + 3, int(std::ceil(glass.height() / s_swellCell)) + 3), s_swellCell, span,
                       0.5 * s_swellCell / (cs * fastest), [&](double t, double dt) {
                           common();
                           m_fluid.set("push", QVector4D(-1, 0, 0, 0));
                           m_fluid.set("press", QVector4D(0, 0, 1, 0));
                           m_fluid.set("click", QVector4D(0, 0, 1, 0));
                           m_fluid.set("clickFinger", 0.0f);
                           m_fluid.set("breeze", QVector3D(0, 1, 0));
                           // its waves at least ~0.15 s long, so broad at its speed
                           moves(t, dt, s_swellMomentum * momentum, f.swellAccel, std::max(0.15, liquid.width / (0.38 * cs)));
                           m_fluid.set("timing", QVector4D(dt, cs * cs, 10 * s_swellCell * s_swellCell / (M_PI * M_PI), s_liquidLevel));
                           m_fluid.set("damping", QVector4D(sloshFade.x(), sloshFade.y(), 0, s_liquidRim));
                       }, vbo);
        } else {
            f.swell = LiquidGlassLayer(); // no momentum: none of it left standing
        }
        for (LiquidGlassFollower *follower : followers) {
            follower->x = followerAt(*follower, span, omega, &follower->v);
        }
        // the breeze rises over about half a second while busy, and dies down over a second after
        f.breeze = busy ? 1 - (1 - f.breeze) * std::exp(-span / 0.5) : f.breeze * std::exp(-span / 1.0);
        f.time = now;
    }
    GLTexture *ripples = f.ripples.textures[f.ripples.current].get();
    if (clickLog() && pool.click.down >= 0 && ripples && span > 0) {
        // the ripples as the click left them this frame, for tools/liquid to hold its model against
        static int frame = 0;
        const QByteArray name = qgetenv("KWIN_LIQUID_GLASS_CLICK_LOG") + "/" + QByteArray::number(++frame).rightJustified(5, '0') + ".f32";
        std::vector<float> state(size_t(ripples->width()) * ripples->height() * 4);
        ripples->bind();
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, state.data());
        ripples->unbind();
        std::vector<float> heights(size_t(ripples->width()) * ripples->height());
        for (size_t i = 0; i < heights.size(); ++i) {
            heights[i] = state[i * 4];
        }
        if (FILE *out = fopen(name.constData(), "wb")) {
            fwrite(heights.data(), sizeof(float), heights.size(), out);
            fclose(out);
        }
        fprintf(clickLog(), "frame %d %.6f %.3f %.3f %.3f %.3f %.3f %.3f %.6f %d %d\n", frame, now, glass.width(), glass.height(), cornerRadii.x(),
                cornerRadii.y(), cornerRadii.z(), cornerRadii.w(), seed, ripples->width(), ripples->height());
        fflush(clickLog());
    }
    GLTexture *swell = f.swell.textures[f.swell.current].get();
    if (!ripples) {
        return 0;
    }

    // the surface, at half size over the background
    const QSize wavesSize((background.width() + 1) / 2, (background.height() + 1) / 2);
    if (!pool.wavesTexture || pool.wavesTexture->size() != wavesSize) {
        pool.wavesFramebuffer.reset();
        pool.wavesTexture = GLTexture::allocate(GL_RGBA16F, wavesSize); // slopes go negative
        if (pool.wavesTexture) {
            pool.wavesTexture->setFilter(GL_LINEAR);
            pool.wavesTexture->setWrapMode(GL_CLAMP_TO_EDGE);
            pool.wavesFramebuffer = std::make_unique<GLFramebuffer>(pool.wavesTexture.get());
        }
    }
    if (!pool.wavesFramebuffer || !pool.wavesFramebuffer->valid()) {
        return 0;
    }
    ShaderManager::instance()->pushShader(m_surface.shader());
    m_surface.set("modelViewProjectionMatrix", projection);
    m_surface.set("ripples", 0);
    m_surface.set("swell", 1);
    m_surface.set("ripplesCell", float(s_ripplesCell));
    m_surface.set("swellCell", float(s_swellCell));
    m_surface.set("origin", QVector2D(QPointF(background.topLeft()) - QPointF(glass.topLeft()) - (drop.center() - middle)));
    m_surface.set("area", QVector2D(background.width(), background.height()));
    // a fresh wave's crest is about this high (the push's speed over the waves' speed, in a straight channel);
    // and, for the foil beneath the frost (Light, Dark Frost), a slosh's from rim to rim of a glass this size
    // (either way) whose slope just leans the glass fully (lean x slope = s_liquidSteep), so the foil lights up
    // as the moves' waves show. On a surface only clicks stir, the crests the press heaps up around it (about a
    // third of how deep it presses at full strength) are the fresh ones, so a click lights the foil whatever the
    // pushes' width.
    const double crest = client ? s_pushSlope * liquid.width / (0.38 * M_PI) : 0.3 * 0.8 * liquid.clickWidth;
    const double sloshCrest = s_liquidSteep / std::max(m_settings.rippleLean.value_or(liquid.amplitude), 0.05) * std::sqrt(glass.width() * glass.height()) / M_PI;
    m_surface.set("gain", QVector4D(1, swell ? 1 : 0, crest, sloshCrest));
    glActiveTexture(GL_TEXTURE1);
    (swell ? swell : ripples)->bind();
    glActiveTexture(GL_TEXTURE0);
    ripples->bind();
    GLFramebuffer::pushFramebuffer(pool.wavesFramebuffer.get());
    vbo->draw(GL_TRIANGLES, 0, 6);
    GLFramebuffer::popFramebuffer();
    glActiveTexture(GL_TEXTURE1);
    (swell ? swell : ripples)->unbind();
    glActiveTexture(GL_TEXTURE0);
    ripples->unbind();
    ShaderManager::instance()->popShader();

    return smoothStep(0, s_liquidFade, f.liveUntil - now);
}

GLTexture *GlassLiquid::underlay(LiquidGlassPool &pool, GLTexture *background, const RectF &within, const QVector4D &look, float lean, double scale, GLVertexBuffer *vbo)
{
    if (!m_underlay) {
        return nullptr;
    }
    const QSize size = background->size();
    if (!pool.underlayTexture || pool.underlayTexture->size() != size || pool.underlayTexture->internalFormat() != background->internalFormat()) {
        pool.underlayFramebuffer.reset();
        pool.underlayTexture = GLTexture::allocate(background->internalFormat(), size);
        if (pool.underlayTexture) {
            pool.underlayTexture->setFilter(GL_LINEAR);
            pool.underlayTexture->setWrapMode(GL_CLAMP_TO_EDGE);
            pool.underlayFramebuffer = std::make_unique<GLFramebuffer>(pool.underlayTexture.get());
        }
    }
    if (!pool.underlayFramebuffer || !pool.underlayFramebuffer->valid()) {
        return nullptr;
    }
    QMatrix4x4 projection;
    projection.ortho(QRectF(0.0, 0.0, within.width(), within.height()));
    ShaderManager::instance()->pushShader(m_underlay.shader());
    m_underlay.set("modelViewProjectionMatrix", projection);
    m_underlay.set("size", QVector2D(size.width(), size.height()));
    m_underlay.set("origin", QVector2D(within.x(), within.y()));
    m_underlay.set("area", QVector2D(within.width(), within.height()));
    m_underlay.set("lean", lean);
    m_underlay.set("light", QVector4D(look.x() * scale, look.y(), look.z(), look.w()));
    m_underlay.set("time", float(std::fmod(glassNow(), 1000.0)));
    m_underlay.set("texUnit", 0);
    m_underlay.set("wavesUnit", 1);

    glActiveTexture(GL_TEXTURE1);
    pool.wavesTexture->bind();
    glActiveTexture(GL_TEXTURE0);
    background->bind();
    GLFramebuffer::pushFramebuffer(pool.underlayFramebuffer.get());
    vbo->draw(GL_TRIANGLES, 0, 6);
    GLFramebuffer::popFramebuffer();
    glActiveTexture(GL_TEXTURE1);
    pool.wavesTexture->unbind();
    glActiveTexture(GL_TEXTURE0);
    ShaderManager::instance()->popShader();
    return pool.underlayTexture.get();
}

} // namespace KWin
