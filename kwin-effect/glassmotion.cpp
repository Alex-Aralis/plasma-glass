/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glassmotion.h"

#include "effect/effecthandler.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace KWin
{

// The glass's own outline: how fast an edge springs back and its middle does (1/s), and how much of that is damped
// (1: no overshoot); how far in the edges start as a glass appears. With [Shape] merge, popups join for this long
// after one appears or moves (s), and let go over this long (s).
static constexpr double s_skinEdge = 21;
static constexpr double s_skinEdgeDamping = 0.42;
static constexpr double s_skinMiddle = 15;
static constexpr double s_skinMiddleDamping = 0.3;
static constexpr double s_skinBorn = 11;
static constexpr double s_neckHold = 0.12;
static constexpr double s_neckRelease = 0.55;
// A bubble (LiquidGlassBubble): the drop it comes up as is this wide (its radius, logical px) and lies this far
// below where it opens; how fast it opens across and up and down (1/s: critically damped) and how long it's a
// drop before (s), all of it for this long at most (s); how far its sides swell on the way (logical px); how long
// it takes to sink back (s), and what share of that to draw together
static constexpr double s_bubbleDrop = 15;
static constexpr double s_bubbleRise = 22;
static constexpr double s_bubbleWiden = 19;
static constexpr double s_bubbleHeighten = 24;
static constexpr double s_bubbleWait = 0.05;
static constexpr double s_bubbleTime = 0.46;
static constexpr double s_bubbleSwell = 7;
static constexpr double s_bubbleSink = 0.27;
static constexpr double s_bubbleDraw = 0.86;
// Splitting off (LiquidGlassBubble::splits): how far the source draws the
// neck out before it's let go, and how far with a way to go; how much of the neck to either side is round, not
// level; how long its sides take to close in, from the drop's own to nothing, when it lets go (Tuning::letGo; s), and
// how long after that what's left of its pull is gone; how fast the drop moves out, grows away from the source and
// along it, and springs to its place once let go (1/s); when it sets off on the first three (s), how long before it
// lets go on the last, and how long after that it's there; and how long it takes to go back (s)
static constexpr double s_splitReach = 36;
static constexpr double s_splitReachFar = 56;
static constexpr double s_splitSide = 32;
static constexpr double s_splitPinch = 0.24;
static constexpr double s_splitGone = 0.09;
static constexpr double s_splitOut = 14;
static constexpr double s_splitGrow = 15;
static constexpr double s_splitWiden = 16;
static constexpr double s_splitSettle = 17;
static constexpr double s_splitOutAt = 0.03;
static constexpr double s_splitGrowAt = 0.05;
static constexpr double s_splitWidenAt = 0.02;
static constexpr double s_splitSettleAt = 0.04;
static constexpr double s_splitHome = 0.34;
// If the window grows meanwhile (KRunner, whose results unfold as they come in), its glass follows as fast as this
// (1/s, critically damped), and stands on its source until it's all but as big (short of this share of it), or for
// this much longer at most (s)
static constexpr double s_frameFollow = 20;
static constexpr double s_splitShort = 0.08;
static constexpr double s_splitHold = 0.35;
static constexpr double s_splitBack = 0.48;
// how far past the drop's sides the foot it stands on flares out, at most (of its width, and logical px), and from
// how far apart it and its source pull together for that, likewise (popups that stack along the screen's side: less,
// or their feet would meet); how round its corners there are where the frame has
// none; and how far the drop's front bulges out while it's small, at most
static constexpr double s_splitFoot = 56;
static constexpr double s_splitFootOf = 0.13;
static constexpr double s_splitPull = 80;
static constexpr double s_splitPullOf = 0.6;
static constexpr double s_splitStackedFoot = 4;
static constexpr double s_splitStackedPull = 40;
static constexpr double s_splitDome = 20;

static bool stepped()
{
    static const bool is = qgetenv("KWIN_LIQUID_GLASS_CLOCK") == "step";
    return is;
}

static double monotonic()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static double s_steppedTo = 0;

bool glassClockStepped()
{
    return stepped();
}

double glassNow()
{
    if (!stepped()) {
        return monotonic();
    }
    if (s_steppedTo == 0) {
        s_steppedTo = 1000; // the same each time, for what goes by it (the shore's shape, the breeze)
    }
    return s_steppedTo;
}

void advanceGlassClock(double s)
{
    s_steppedTo = glassNow() + std::max(s, 0.0);
}

double followerAt(const LiquidGlassFollower &follower, double dt, double omega, double *velocity)
{
    const double e0 = follower.x - follower.target;
    const double k = std::exp(-omega * dt);
    if (velocity) {
        *velocity = (follower.v - omega * (follower.v + omega * e0) * dt) * k;
    }
    return follower.target + (e0 + (follower.v + omega * e0) * dt) * k;
}

double smoothStep(double a, double b, double x)
{
    const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// How far a critically damped spring let go at 0 has come at t of `whole`, all the way by then
static double springOpen(double t, double omega, double whole)
{
    const auto at = [omega](double t) {
        return 1 - (1 + omega * t) * std::exp(-omega * t);
    };
    return std::clamp(at(std::clamp(t, 0.0, whole)) / at(whole), 0.0, 1.0);
}

double LiquidGlassBubble::pace() const
{
    return std::max(effects->animationTimeFactor(), 0.01) / tuning.speed;
}

double LiquidGlassBubble::pinches() const
{
    return tuning.letGo - s_splitPinch;
}

double LiquidGlassBubble::settles() const
{
    return tuning.letGo - s_splitSettleAt;
}

double LiquidGlassBubble::whole() const
{
    return tuning.letGo + s_splitHome;
}

double LiquidGlassBubble::clock(double t, double held, double turned) const
{
    const double since = std::max(t - this->since, 0.0) / pace();
    switch (way) {
    case Rising:
        return std::clamp(since - held, 0.0, whole());
    case Sinking:
        // the way it came, but it sets off at once
        return turned * std::pow(1 - std::min(since / s_splitBack, 1.0), 1.5);
    default:
        return whole();
    }
}

double LiquidGlassBubble::on(double t) const
{
    return clock(t, held, turned);
}

double LiquidGlassBubble::growing(double t) const
{
    return clock(t, 0, turnedGrowing);
}

void LiquidGlassBubble::follow(const RectF &frame, double t)
{
    const double at[] = {frame.left(), frame.top(), frame.right(), frame.bottom()};
    const double was[] = {followed.left(), followed.top(), followed.right(), followed.bottom()};
    const double dt = std::clamp(t - followedTime, 0.0, 0.1), before = on(followedTime);
    if (followedTime >= 0) {
        for (int axis = 0; axis < 2; ++axis) {
            // as far as both edges move the window only moves, and takes its glass along
            const double low = at[axis] - was[axis], high = at[axis + 2] - was[axis + 2];
            const double moved = low * high <= 0 ? 0 : std::abs(low) < std::abs(high) ? low : high;
            lag[axis].x -= low - moved;
            lag[axis + 2].x -= high - moved;
        }
        for (LiquidGlassFollower &edge : lag) {
            edge.x = followerAt(edge, dt, s_frameFollow, &edge.v);
        }
    }
    followed = frame;
    followedTime = std::max(followedTime, t);
    if (splits && way == Rising && held < s_splitHold) {
        const double across = std::max(std::abs(lag[0].x), std::abs(lag[2].x)) / std::max(frame.width(), 1.0);
        const double down = std::max(std::abs(lag[1].x), std::abs(lag[3].x)) / std::max(frame.height(), 1.0);
        // (once its neck closes in there's no going back)
        if (std::max(across, down) > s_splitShort && before <= pinches() && on(t) > pinches()) {
            held = std::min(growing(t) - pinches(), s_splitHold);
        }
    }
}

RectF LiquidGlassBubble::home(const RectF &frame, double t) const
{
    if (way == Still) {
        return frame;
    }
    const double by = 1 - settled(t);
    // (where it stands on its source it stays)
    const auto edge = [&](int i) {
        return splits && i == side ? 0 : lag[i].x * by;
    };
    return frame.adjusted(edge(0), edge(1), edge(2), edge(3));
}

QSizeF LiquidGlassBubble::open(double t) const
{
    const double on = (t - since) / pace();
    if (splits && way != Still) {
        const double on = growing(t);
        const double away = springOpen(on - s_splitGrowAt, s_splitGrow, whole() - s_splitGrowAt);
        const double along = springOpen(on - s_splitWidenAt, s_splitWiden, whole() - s_splitWidenAt);
        return side % 2 ? QSizeF(along, away) : QSizeF(away, along);
    }
    switch (way) {
    case Rising:
        return QSizeF(springOpen(on - s_bubbleWait, s_bubbleWiden, s_bubbleTime - s_bubbleWait),
                      springOpen(on - (1 - 0.4 * ahead) * s_bubbleWait, s_bubbleWiden + (s_bubbleHeighten - s_bubbleWiden) * ahead, s_bubbleTime - s_bubbleWait));
    case Sinking: {
        // it draws together slowly at first, and where it's wide, across sooner than up and down
        const double u = std::clamp(on / (s_bubbleDraw * s_bubbleSink), 0.0, 1.0);
        return QSizeF(from.width() * (1 - std::pow(u, 1.8)), from.height() * (1 - std::pow(u, 1.8 + 0.6 * ahead)));
    }
    default:
        return QSizeF(1, 1);
    }
}

double LiquidGlassBubble::drawnOut() const
{
    return s_splitReach + (s_splitReachFar - s_splitReach) * smoothStep(20, 120, gap);
}

RectF LiquidGlassBubble::box(const RectF &window, double t) const
{
    if (way == Still) {
        return window;
    }
    const RectF frame = home(window, t);
    const QSizeF open = this->open(t);
    const auto between = [](double a, double b, double t) {
        return a + (b - a) * t;
    };
    if (splits) {
        const double on = this->on(t);
        const bool upright = side % 2;
        const double depth = upright ? frame.height() : frame.width(), width = upright ? frame.width() : frame.height();
        // out of the source: from hidden in it, as far as it's drawn out, and from there to its place (it
        // stays close to it while it stands on it, or its foot couldn't hold it, and is drawn out as the neck closes)
        const double from = -2 * drop - 4, out = drawnOut(), stand = std::min({out, 0.3 * depth, (stacked ? 0.2 : 0.25) * std::min(stacked ? s_splitStackedPull : s_splitPull, s_splitPullOf * width)});
        const double drawn = between(from, stand, springOpen(growing(t) - s_splitOutAt, s_splitOut, whole() - s_splitOutAt))
            + (out - stand) * springOpen(on - pinches(), s_splitOut, whole() - pinches());
        const double near = between(drawn, gap, springOpen(on - settles(), s_splitSettle, whole() - settles()));
        const double far = near + between(2 * drop, depth, upright ? open.height() : open.width());
        // and along it
        const double x = std::clamp((upright ? at.x() : at.y()) * width, span[0], span[1]), wide = upright ? open.width() : open.height();
        const double left = between(x - drop, 0, wide), right = between(x + drop, width, wide);
        switch (side) {
        case 0:
            return RectF(QPointF(frame.left() - gap + near, frame.top() + left), QPointF(frame.left() - gap + far, frame.top() + right));
        case 1:
            return RectF(QPointF(frame.left() + left, frame.top() - gap + near), QPointF(frame.left() + right, frame.top() - gap + far));
        case 2:
            return RectF(QPointF(frame.right() + gap - far, frame.top() + left), QPointF(frame.right() + gap - near, frame.top() + right));
        default:
            return RectF(QPointF(frame.left() + left, frame.bottom() + gap - far), QPointF(frame.left() + right, frame.bottom() + gap - near));
        }
    }
    // the drop, whole inside the frame, which itself swells first and shrinks last
    const double on = t - since;
    const double size = way == Rising ? 0.35 + 0.65 * smoothStep(0, pace() * 1.6 * s_bubbleWait, on) : 1 - 0.6 * smoothStep(pace() * 0.7 * s_bubbleSink, pace() * s_bubbleSink, on);
    const double radius = size * std::min({s_bubbleDrop, frame.width() / 2, frame.height() / 2});
    const double x = std::clamp(frame.x() + at.x() * frame.width(), frame.left() + radius, frame.right() - radius);
    const double y = std::clamp(frame.y() + at.y() * frame.height() + s_bubbleRise, frame.top() + radius, frame.bottom() - radius);
    return RectF(QPointF(between(x - radius, frame.left(), open.width()), between(y - radius, frame.top(), open.height())),
                 QPointF(between(x + radius, frame.right(), open.width()), between(y + radius, frame.bottom(), open.height())));
}

double LiquidGlassBubble::closed(double t) const
{
    return smoothStep(pinches(), tuning.letGo, on(t));
}

double LiquidGlassBubble::settled(double t) const
{
    if (way == Still) {
        return 1;
    }
    if (splits) {
        // (from when nothing's left of its neck)
        return smoothStep(tuning.letGo + s_splitGone, whole(), on(t));
    }
    const QSizeF open = this->open(t);
    return smoothStep(0.96, 1, std::min(open.width(), open.height()));
}

LiquidGlassNeck LiquidGlassBubble::neck(const RectF &window, double t, double pulled) const
{
    const double on = this->on(t);
    const bool upright = side % 2;
    const RectF drop = box(window, t), frame = home(window, t);
    const double low = upright ? drop.left() : drop.top(), high = upright ? drop.right() : drop.bottom();
    const double apart[] = {drop.left() - (frame.left() - gap), drop.top() - (frame.top() - gap), frame.right() + gap - drop.right(), frame.bottom() + gap - drop.bottom()};
    // The drop stands on it with all its width at first; then its sides close in on where that came out, but off the
    // drop's corners
    const double from = upright ? frame.left() + std::clamp(at.x() * frame.width(), span[0], span[1]) : frame.top() + std::clamp(at.y() * frame.height(), span[0], span[1]);
    const double in = std::min(40.0, (high - low) / 2);
    const double to = std::clamp(from, low + in, high - in), closed = this->closed(t);
    // (it flares out where it stands on the source, the less the smaller the drop is)
    const double flare = tuning.foot * std::min(stacked ? s_splitStackedFoot : s_splitFoot, s_splitFootOf * (high - low));
    const double pull = std::min(stacked ? s_splitStackedPull : s_splitPull, s_splitPullOf * (high - low));
    const double left = low - flare + (to - low + flare) * closed, right = high + flare + (to - high - flare) * closed;
    // Halfway along they meet where they pull together from twice as far apart as they are. That's the same all
    // over the neck's level middle and falls off to its sides (outline.glsl), so this is as strong as it takes to
    // have the neck `half` wide there, past the level part: with none of it left the two are only just joined, and
    // then let go
    const double half = std::min((right - left) / 2, s_splitSide), level = (right - left) / 2 - half;
    const double fall = 1.6 * half + 12;
    const double between = std::clamp(apart[side] - pulled, 0.0, 64.0);
    // (while it stands, no more than its foot is to have, nor than a thin drop's sides have room for)
    const double most = std::min(pull, between + 0.9 * (upright ? drop.height() : drop.width())) + 300 * closed;
    const double strength = std::min(most, std::max(2 * between * std::exp(half * half / (fall * fall)) + 26 * smoothStep(0, 14, half), pull * (1 - closed)))
        * smoothStep(0, 0.05, on) * (1 - smoothStep(tuning.letGo, tuning.letGo + s_splitGone, on));
    return LiquidGlassNeck{strength, (left + right) / 2, level, fall, !upright};
}

RectF LiquidGlassBubble::reach(const RectF &window) const
{
    const RectF frame = window.adjusted(std::min(lag[0].x, 0.0), std::min(lag[1].x, 0.0), std::max(lag[2].x, 0.0), std::max(lag[3].x, 0.0));
    // past the frame as far as its skin does, and on to the source (round whose corners, if it's a panel)
    // (and as far past it as it's drawn out further than its place is)
    const double foot = std::max(tuning.foot, 1.0) * s_splitFoot, out = s_shapeMargin + std::max(drawnOut() - gap, 0.0), in = gap + (source ? drop : 0);
    switch (side) {
    case 0:
        return frame.adjusted(-in, -foot, out, foot);
    case 1:
        return frame.adjusted(-foot, -in, foot, out);
    case 2:
        return frame.adjusted(-out, -foot, in, foot);
    default:
        return frame.adjusted(-foot, -out, foot, in);
    }
}

double LiquidGlassBubble::shows(double t) const
{
    if (way == Still) {
        return 1;
    }
    const QSizeF open = this->open(t);
    return smoothStep(0.5, 0.95, std::min(open.width(), open.height()));
}

double LiquidGlassBubble::opacity(double t) const
{
    if (splits) {
        return 1; // it comes out of something, and goes back into it
    }
    const double on = t - since;
    switch (way) {
    case Rising:
        return smoothStep(0, pace() * s_bubbleWait, on);
    case Sinking:
        return 1 - smoothStep(pace() * 0.78 * s_bubbleSink, pace() * s_bubbleSink, on);
    default:
        return 1;
    }
}

void LiquidGlassBubble::takeOver(const LiquidGlassBubble &other, double t)
{
    at = other.at;
    ahead = other.ahead;
    // (the windows needn't be as big: it goes from the one frame to the other as if its window had changed)
    std::copy(std::begin(other.lag), std::end(other.lag), std::begin(lag));
    followed = other.followed;
    followedTime = other.followedTime;
    if (splits) {
        const double grown = other.growing(t);
        held = grown - other.on(t);
        since = t - grown * pace();
        return;
    }
    // a bubble doesn't go back the way it came: from where it was as high, then
    const double high = other.open(t).height();
    since = t;
    while (open(t).height() < high && t - since < pace() * s_bubbleTime) {
        since -= pace() * 0.004;
    }
}

bool LiquidGlassBubble::over(double t) const
{
    return gone || t - since >= pace() * (splits ? (way == Sinking ? s_splitBack : whole() + held) : (way == Sinking ? s_bubbleSink : s_bubbleTime));
}

// Where the window is drawn at t, from where it is, going by the last frames
QPointF LiquidGlassSkin::shiftAt(double t) const
{
    if (shiftTime < 0 || t - shiftTime > 0.1 || shift.isNull()) {
        return shift;
    }
    // it slides home and stops there, not past it
    const QPointF on = shift + shiftSpeed * std::max(t - shiftTime, 0.0);
    return QPointF(on.x() * shift.x() > 0 ? on.x() : 0, on.y() * shift.y() > 0 ? on.y() : 0);
}

// Takes a glass's edges on to the frame being painted. Each is a mass on a spring to where it belongs, damped
// against the glass's own speed: it trails as the glass sets off, overshoots as it stops and rings a little.
void LiquidGlassSkin::step(const RectF &to, double now, const LiquidGlassBubble &drop, const Give &give)
{
    if (time >= now) {
        return; // it's there already
    }
    const double at[] = {to.left(), to.top(), to.right(), to.bottom()};
    const bool first = time < 0;
    const bool bubble = drop.way != LiquidGlassBubble::Still;
    const bool elastic = give.stretch > 0;
    if (first) {
        // it appears drawn together, and springs open
        const double in = bubble ? 0 : std::min(s_skinBorn, 0.12 * std::min(to.width(), to.height()));
        for (int i = 0; i < 4; ++i) {
            const double from = at[i] + (i < 2 ? in : -in);
            edges[i] = {elastic ? from : at[i], 0};
            middles[i] = edges[i];
        }
        stuckUntil = now + s_neckHold;
        sticky = give.merges ? 1 : 0;
    }
    // after a pause (nothing was drawn, so nothing moved) it carries on from now
    const double span = first ? 0 : std::min(now - time, 1.0 / 30);
    const double was[] = {glass.left(), glass.top(), glass.right(), glass.bottom()};
    live = bubble;
    float *const ends4[] = {&pull[0], &pull[1], &pull[2], &pull[3]};
    float *const middles4[] = {&bulge[0], &bulge[1], &bulge[2], &bulge[3]};
    for (int axis = 0; axis < 2 && span > 0; ++axis) {
        // while it grows or shrinks, what it shows reaches to its very edge (KRunner's results, unfolding):
        // nothing there to stretch. The edges only ring once it has its size
        const double grows = std::abs((at[axis + 2] - at[axis]) - (was[axis + 2] - was[axis])) / span;
        held[axis] = std::clamp(held[axis] + (grows > 20 && !bubble ? span / 0.03 : -span / 0.12), 0.0, 1.0);
    }
    const int steps = std::max(1, int(std::ceil(span * 960)));
    const double dt = span / steps;
    for (int i = 0; i < 4; ++i) {
        const double from = first ? at[i] : was[i];
        const double speed = span > 0 ? (at[i] - from) / span : 0;
        const auto run = [&](Spring &spring, double omega, double damping) {
            for (int n = 0; n < steps && dt > 0; ++n) {
                const double target = from + speed * dt * (n + 1);
                spring.v += (omega * omega * (target - spring.x) - 2 * damping * omega * (spring.v - speed)) * dt;
                spring.x += spring.v * dt;
            }
            // however far the glass jumps, it only stretches so far
            const double off = std::clamp(spring.x - at[i], -2.5 * s_skinMost, 2.5 * s_skinMost);
            spring.x = at[i] + off;
            spring.v = std::clamp(spring.v, -4000.0, 4000.0);
            if (std::abs(off) > 0.1 || std::abs(spring.v - speed) > 2 || std::abs(speed) > 1) {
                live = true;
            }
            return i < 2 ? -off : off; // out of the glass
        };
        if (!elastic) {
            edges[i] = middles[i] = {at[i], 0};
            *ends4[i] = *middles4[i] = 0;
            continue;
        }
        const double edge = run(edges[i], s_skinEdge, s_skinEdgeDamping);
        const double middle = run(middles[i], s_skinMiddle, s_skinMiddleDamping);
        // pushed in, an edge gives less than it stretches out: there's glass behind it
        const auto drawn = [&give](double off) {
            return give.stretch * s_skinMost * std::tanh((off < 0 ? 0.6 * off : off) / s_skinMost);
        };
        // on thin glass, as much less
        const double room = std::min(1.0, std::min(to.width(), to.height()) / 90) * (1 - smoothStep(0, 1, held[i % 2]));
        double ends = 0.6 * drawn(edge) * room;
        double more = 0.7 * drawn(middle) * room - 0.5 * ends;
        if (drop.way == LiquidGlassBubble::Rising) {
            // a bubble is pressed from within: no edge of it trails inward, and its sides swell until it's open
            const QSizeF open = drop.open(now);
            const double opened = std::min(open.width(), open.height()), firm = smoothStep(0.9, 1, opened);
            ends = ends < 0 ? ends * firm : ends;
            more = (more < 0 ? more * firm : more) + give.stretch * s_bubbleSwell * smoothStep(0, 0.25, opened) * (1 - opened) * room;
        }
        if (drop.splits && bubble && i == (drop.side + 2) % 4) {
            // what comes out of a surface comes out round
            const QSizeF open = drop.open(now);
            const double wide = i % 2 ? to.width() : to.height();
            more += give.stretch * std::min(s_splitDome, 0.13 * wide) * (1 - smoothStep(0.2, 0.9, std::min(open.width(), open.height())));
        }
        *ends4[i] = ends;
        *middles4[i] = more;
    }
    if (!live) {
        pull = bulge = QVector4D();
        for (int i = 0; i < 4; ++i) {
            edges[i] = middles[i] = {at[i], 0};
        }
    }
    if (give.merges) {
        // moving glass is sticky: it joins the next as it comes near, and lets go once it's come to rest
        const double speed = span > 0 ? std::hypot(at[0] - was[0], at[1] - was[1]) / span : 0;
        if (!first && speed > 40) {
            stuckUntil = now + s_neckHold;
            live = true;
            sticky = std::min(1.0, sticky + span * 8);
        } else if (now > stuckUntil) {
            sticky = std::max(0.0, sticky - span / s_neckRelease);
        }
        live = live || sticky > 0;
    } else {
        sticky = 0;
    }
    glass = to;
    time = now;
}

} // namespace KWin
