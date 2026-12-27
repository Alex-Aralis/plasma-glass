/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// How a Liquid Glass surface moves (plasma-glass): its edges on springs, and the drop of glass a popup comes as, off
// the panel or the screen's side. Geometry and time only: glasswindows.cpp runs it, shaders/outline.glsl draws it.
#pragma once

#include "core/rect.h"
#include "effect/globals.h"

#include <QPointF>
#include <QSizeF>
#include <QVector4D>

namespace KWin
{

class EffectWindow;
struct LiquidGlassBubble;

// How far an edge is drawn from where it belongs at most (logical px), with [Shape] stretch 1
inline constexpr double s_skinMost = 14;
// how far past the glass it's drawn while it moves (logical px): that and more than half of how far apart popups join
inline constexpr int s_shapeMargin = 24;
// how small what's in the window is at first, while it comes up as a drop
inline constexpr double s_bubbleContent = 0.88;
// the radius of the drop that splits off something, at most (logical px); and how far off the screen its edge is taken
// to be, so that no light runs along it
inline constexpr double s_splitDrop = 15;
inline constexpr double s_splitEdge = 2;

/// Seconds on the monotonic clock. With KWIN_LIQUID_GLASS_CLOCK=step it stands still but for Advance() on D-Bus,
/// for tools/preview/jumps.sh: each frame it records is then exactly as far on as the last
double glassNow();
void advanceGlassClock(double s); // (no use unless it's stepped)
bool glassClockStepped();

/// 0 at a, 1 at b, eased
double smoothStep(double a, double b, double x);

// a critically damped follower of where the glass is or how big: it smooths the steps a window moves in (a
// pointer's 60 Hz against faster frames), and its speed and acceleration are what the liquid feels
struct LiquidGlassFollower
{
    double x = 0;
    double v = 0;
    double target = 0;
};

/// where a follower is dt s on, and how fast it goes (it closes in on its target critically damped, at omega 1/s;
/// exact while the target holds, as it does between frames)
double followerAt(const LiquidGlassFollower &follower, double dt, double omega, double *velocity = nullptr);

// how a glass's edges trail it as it moves, like a drop's skin: each on a spring to where it belongs, and its
// middle on a slower one
struct LiquidGlassSkin
{
    struct Spring
    {
        double x = 0; // logical px, on the desktop
        double v = 0;
    };
    double time = -1; // s: when it was last here (-1: not yet)
    RectF glass; // where the glass was then
    Spring edges[4]; // left, top, right, bottom
    Spring middles[4];
    QVector4D pull, bulge; // how far out each is drawn (logical px)
    double held[2] = {0, 0}; // 1: the glass is getting wider (or higher), so the edges that way keep to it
    double sticky = 0; // 1..0: how strongly it joins the glass next to it
    double stuckUntil = 0; // s: it starts to let go then
    bool live = false; // it's still moving
    // where another effect (sliding it in) last drew it, from where it is, how fast that went and when; and how
    // opaque: the glass beneath it is drawn first and has to guess
    QPointF shift;
    QPointF shiftSpeed;
    double shiftTime = -1;
    double opacity = 1;
    QPointF shiftAt(double t) const;

    // how it gives: how far its edges trail ([Shape] stretch; 0: not at all), and whether it joins the next
    struct Give
    {
        double stretch = 0;
        bool merges = false;
    };
    void step(const RectF &glass, double now, const LiquidGlassBubble &drop, const Give &give);
};

// what joins a glass to what it splits off: from how far apart they pull together, about the middle of it; where
// that is, along the source; how far to either side it's as much; and how soon it falls off from there
struct LiquidGlassNeck
{
    double strength = 0;
    double middle = 0;
    double level = 0;
    double fall = 0;
    bool sideways = false; // they're side by side
};

// a window coming up out of the screen as a bubble, and sinking back into one as it closes, where KWin would
// slide it in from the screen's edge: a drop of glass that swells to the window's frame. Or it splits off what's
// there, as a cell divides: the drop bulges out of the panel or the screen's side, draws a neck out behind it that
// pinches off, and springs to its place; and closing it goes back into that
struct LiquidGlassBubble
{
    enum Way {
        Still,
        Rising,
        Sinking,
    };
    Way way = Still;
    double since = 0; // s: when it set off
    QPointF at; // where in the frame the drop is (0..1 each way)
    double ahead = 0; // how much sooner it opens up and down than across (0..1: the wider it is)
    QSizeF from; // how far open it was as it began to sink (0..1 each way)
    bool sideways = false; // KWin slides it in from the side, not from above or below
    bool bubbles = false; // it's a window that comes and goes like this
    bool gone = false; // it was opened again on its way out: the new window goes on with its drop (takeOver())

    // [Shape] foot, letGo and speed, as they were when it set off
    struct Tuning
    {
        double foot = 1; // how far the foot it stands on flares out (0: not at all)
        double letGo = 0.58; // s: when its neck has pinched off
        double speed = 1;
        bool operator==(const Tuning &) const = default;
    };
    Tuning tuning;
    double pace() const; // s a second of it takes, at that speed and the one set for all animations
    double pinches() const; // s: when its neck starts to close in,
    double settles() const; // when it springs to its place,
    double whole() const; // and when it's there

    bool splits = false; // off what's on that side of it:
    bool stacked = false; // there may be others next to it along that side
    int side = 3; // 0 left, 1 top, 2 right, 3 bottom
    EffectWindow *source = nullptr; // a panel (none: the screen's edge)
    double gap = 0; // logical px from the frame to that
    double drop = 0; // the drop's radius
    double span[2] = {0, 0}; // where along the source the drop may come out, from the frame's left (or top)
    double turned = 0; // s into its coming (on()) it was when it turned back
    double turnedGrowing = 0; // and growing()
    double held = 0; // s: how long it has stood on its source for the window to grow
    double clock(double t, double held, double turned) const;
    double on(double t) const; // s: how far into its coming it is
    double growing(double t) const; // s: and how far as to its size, which doesn't wait
    double closed(double t) const; // how far the neck's sides have moved in (0..1: it lets go)
    double drawnOut() const; // how far off its source it goes before it's let go
    double settled(double t) const; // how nearly it's the window's own frame, on its last way home (0..1)
    // the neck, as shaders/outline.glsl takes it but in logical px on the desktop: `pulled`: how far the drop's skin
    // reaches towards the source
    LiquidGlassNeck neck(const RectF &frame, double t, double pulled) const;
    RectF reach(const RectF &frame) const; // all it may cover

    // The window may grow while it comes: each edge of the frame it opens to follows the window's, so far behind
    // (left, top, right, bottom; logical px)
    LiquidGlassFollower lag[4];
    RectF followed; // the window's frame it has followed last, and when (s; -1: none yet)
    double followedTime = -1;
    void follow(const RectF &frame, double t);
    RectF home(const RectF &frame, double t) const; // the frame it opens to

    QSizeF open(double t) const; // how far open it is, each way (0: a drop, 1: the frame)
    RectF box(const RectF &frame, double t) const; // and its glass, in that frame
    double shows(double t) const; // how much of what's in the window is to be seen (0..1)
    double opacity(double t) const;
    bool over(double t) const;
    /// comes from where `other`, on its way out in the same place, has got to by `t`
    void takeOver(const LiquidGlassBubble &other, double t);
};

} // namespace KWin
