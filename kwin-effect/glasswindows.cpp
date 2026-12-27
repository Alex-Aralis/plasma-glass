/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "liquidglass.h"

#include "core/output.h"
#include "core/pixelgrid.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "wayland/slide.h"
#include "wayland/surface.h"
#include "window.h"

#include <QWindow>

#include <algorithm>
#include <cmath>

namespace KWin
{

// On thin glass (a panel, 44-46 px) the bevel takes up at most this share of the short side, its refraction shrinking
// with it, so the glass still has a flat middle and the bevel doesn't fold over
static constexpr qreal s_thinBevel = 0.35;
// How far short of halfway to the popup next to it an edge stays (logical px). With [Shape] merge, popups up to this far
// apart join (each draws half of it, and 40 px, its shadow, is as far as it may); half the neck's width, of how wide
// they face each other
static constexpr double s_skinClear = 3;
static constexpr double s_neckReach = 44;
static constexpr double s_neckWidth = 0.3;

// A notification's popup: they come and go beside each other
static bool isPopup(const EffectWindow *w)
{
    return w->isNotification() || w->isCriticalNotification();
}

// Whether a window comes and goes as a drop of glass: those KWin slides in from the screen's edge (notifications' popups,
// and what asks for it: the launcher's and the tray's), and KRunner's, which it slides or scales, by where that's
// set to show. Not panels: they only hide behind the edge
bool LiquidGlassEffect::bubbles(EffectWindow *w) const
{
    if (w->isDock()) {
        return false;
    }
    if (isPopup(w) || w->windowClass().contains(QLatin1String("krunner"))) {
        return true;
    }
    if (const SurfaceInterface *surface = w->surface()) {
        return surface->slideOnShowHide() != nullptr;
    }
    const QWindow *internal = w->internalWindow();
    return internal && internal->property("kwin_slide").isValid();
}

// The side a window comes in from: 0 left, 1 top, 2 right, 3 bottom
int LiquidGlassEffect::sideOf(EffectWindow *w, const RectF &frame) const
{
    const RectF screen = w->screen()->geometryF();
    const double gaps[] = {frame.left() - screen.left(), frame.top() - screen.top(), screen.right() - frame.right(), screen.bottom() - frame.bottom()};
    if (isPopup(w)) {
        // (as KWin's slidingnotifications effect has it)
        const bool centred = frame.left() < screen.center().x() && screen.center().x() < frame.right();
        return centred ? (gaps[1] <= gaps[3] ? 1 : 3) : (gaps[0] <= gaps[2] ? 0 : 2);
    }
    if (const SurfaceInterface *surface = w->surface()) {
        if (const auto slide = surface->slideOnShowHide()) {
            switch (slide->location()) {
            case SlideInterface::Left:
                return 0;
            case SlideInterface::Top:
                return 1;
            case SlideInterface::Right:
                return 2;
            default:
                return 3;
            }
        }
    }
    return w->isAppletPopup() ? std::min_element(gaps, gaps + 4) - gaps : 1; // KRunner, wherever it is
}

// What a window on its way in or out splits off or goes back into: a panel on the side it comes in from, or else
// the screen's edge there
void LiquidGlassEffect::findSource(EffectWindow *w, const RectF &frame, LiquidGlassBubble &bubble) const
{
    const RectF screen = w->screen()->geometryF();
    const int side = bubble.side;
    const bool upright = side % 2;
    const double width = upright ? frame.width() : frame.height();
    const auto gapTo = [&](const RectF &box) {
        // from the frame to the near edge of what's on that side
        const double gaps[] = {frame.left() - box.right(), frame.top() - box.bottom(), box.left() - frame.right(), box.top() - frame.bottom()};
        return gaps[side];
    };
    const double toScreen[] = {frame.left() - screen.left(), frame.top() - screen.top(), screen.right() - frame.right(), screen.bottom() - frame.bottom()};
    bubble.source = nullptr;
    bubble.gap = toScreen[side] + s_splitEdge;
    bubble.drop = std::min({s_splitDrop, frame.width() / 2, frame.height() / 2});
    bubble.span[0] = std::min(bubble.drop, width / 2);
    bubble.span[1] = width - bubble.span[0];
    for (const auto &[other, info] : m_windows) {
        if (!other->isDock() || other->isDeleted() || !other->isVisible() || other->screen() != w->screen()) {
            continue;
        }
        const RectF panel = glassOf(other, info);
        const double gap = gapTo(panel), thick = upright ? panel.height() : panel.width();
        // where along the frame it is, but for its corners
        const double start = (upright ? panel.left() - frame.left() : panel.top() - frame.top()) + thick / 2;
        const double end = (upright ? panel.right() - frame.left() : panel.bottom() - frame.top()) - thick / 2;
        const double low = std::max(start, bubble.drop), high = std::min(end, width - bubble.drop);
        if (panel.isEmpty() || thick < 16 || gap < -8 || gap > 160 || gap >= bubble.gap || low > high) {
            continue;
        }
        bubble.source = other;
        bubble.gap = gap;
        bubble.drop = std::min(bubble.drop, thick / 2 - 3);
        bubble.span[0] = low;
        bubble.span[1] = high;
    }
}

// A window that's just come, about to be drawn for the first time: it comes up as a drop of glass, if it's glass
void LiquidGlassEffect::riseAsBubble(EffectWindow *w, BlurEffectData &data)
{
    if (m_settings.arrive == GlassSettings::Arrive::Slide || !m_settings.glass() || !m_windowPass || effects->animationTimeFactor() <= 0
        || effects->activeFullScreenEffect() || !w->isOnCurrentDesktop() || !w->isOnCurrentActivity() || !bubbles(w)) {
        return;
    }
    const RegionF region = blurRegion(w);
    const RectF frame = region.boundingRect().translated(w->pos());
    if (frame.isEmpty() || liquidGlassCorners(region, region.boundingRect()).isNull()) {
        return;
    }
    LiquidGlassBubble &bubble = data.bubble;
    bubble.way = LiquidGlassBubble::Rising;
    bubble.since = m_frameTime;
    bubble.follow(frame, m_frameTime);
    bubble.bubbles = true;
    // KWin's other effects leave a window that's taken alone (its scale effect; the sliding ones don't ask)
    w->setData(WindowAddedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    w->setData(WindowClosedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    bubble.at = QPointF(0.5, 0.5);
    bubble.ahead = std::clamp(frame.width() / frame.height() - 1, 0.0, 1.0);
    bubble.side = sideOf(w, frame);
    bubble.sideways = isPopup(w) && bubble.side % 2 == 0;
    if (w->isAppletPopup()) {
        // out of its panel: where the pointer opened it, if it did
        const QPointF pointer = effects->cursorPos();
        const double x = (pointer.x() - frame.left()) / frame.width(), y = (pointer.y() - frame.top()) / frame.height();
        const double off[] = {pointer.x() - frame.left(), pointer.y() - frame.top(), pointer.x() - frame.right(), pointer.y() - frame.bottom()};
        const double along = bubble.side % 2 ? x : y;
        const double from = along > -0.2 && along < 1.2 && std::abs(off[bubble.side]) < 120 ? std::clamp(along, 0.0, 1.0) : 0.5;
        const double near = bubble.side < 2 ? 0 : 1;
        bubble.at = bubble.side % 2 ? QPointF(from, near) : QPointF(near, from);
    }
    bubble.splits = m_settings.arrive == GlassSettings::Arrive::Split;
    bubble.stacked = isPopup(w);
    if (bubble.splits) {
        findSource(w, frame, bubble);
        effects->addRepaint(bubble.reach(frame));
    }
}

void LiquidGlassEffect::slotWindowClosed(EffectWindow *w)
{
    m_added.erase(w);
    const auto it = m_windows.find(w);
    if (it == m_windows.end() || !it->second.bubble.bubbles || !it->second.windowTexture) {
        return;
    }
    LiquidGlassBubble &bubble = it->second.bubble;
    if (m_settings.arrive == GlassSettings::Arrive::Slide || effects->animationTimeFactor() <= 0 || effects->activeFullScreenEffect() || !w->isOnCurrentDesktop() || !w->isOnCurrentActivity()) {
        return;
    }
    const double now = glassNow();
    if (const bool splits = m_settings.arrive == GlassSettings::Arrive::Split; bubble.way == LiquidGlassBubble::Still && splits != bubble.splits) {
        bubble.splits = splits; // set otherwise since it came
    }
    bubble.from = bubble.open(now);
    bubble.turned = bubble.on(now);
    bubble.turnedGrowing = bubble.growing(now);
    if (bubble.way == LiquidGlassBubble::Still) {
        bubble.followedTime = -1;
        std::fill(std::begin(bubble.lag), std::end(bubble.lag), LiquidGlassFollower());
    }
    if (bubble.splits && bubble.way == LiquidGlassBubble::Still) {
        // (it may have moved since, and the panel too)
        findSource(w, frameOf(w, it->second), bubble);
    }
    bubble.way = LiquidGlassBubble::Sinking;
    bubble.since = now;
    m_sinking[w] = EffectWindowDeletedRef(w);
    // over what gets the focus now: a full-screen window would cover it at once
    effects->setElevatedWindow(w, true);
    w->addRepaintFull();
}

void LiquidGlassEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen)
{
    m_painted = deviceRegion;
    effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
}

void LiquidGlassEffect::postPaintScreen()
{
    const double now = glassNow();
    std::vector<EffectWindowDeletedRef> sunk; // letting go of a window deletes it, and its data here
    for (auto &[w, data] : m_windows) {
        if (data.bubble.way == LiquidGlassBubble::Still) {
            continue;
        }
        w->addRepaintFull();
        effects->addRepaint(w->expandedGeometry());
        if (data.bubble.splits) {
            effects->addRepaint(data.bubble.reach(frameOf(w, data)));
            if (data.bubble.source) {
                data.bubble.source->addRepaintFull(); // its edge opens where the drop comes out
            }
        }
        if (!data.bubble.over(now)) {
            continue;
        }
        if (data.bubble.way == LiquidGlassBubble::Rising) {
            data.bubble.way = LiquidGlassBubble::Still;
        } else if (const auto held = m_sinking.find(w); held != m_sinking.end()) {
            sunk.push_back(held->second);
            m_sinking.erase(held);
        }
    }
    sunk.clear();
    effects->postPaintScreen();
}

// Where a window's frame is: the box its blur region fills
RectF LiquidGlassEffect::frameOf(const EffectWindow *w, const BlurEffectData &data) const
{
    return blurRegion(const_cast<EffectWindow *>(w)).boundingRect().translated(w->pos() + data.skin.shiftAt(m_frameTime));
}

// and its glass: that, or the drop it comes up as
RectF LiquidGlassEffect::glassOf(const EffectWindow *w, const BlurEffectData &data) const
{
    return data.bubble.box(frameOf(w, data), m_frameTime);
}

// The neck from a window that's splitting off to what it splits off
LiquidGlassNeck LiquidGlassEffect::neckOf(const EffectWindow *w, const BlurEffectData &data) const
{
    const int side = data.bubble.side;
    return data.bubble.neck(frameOf(w, data), m_frameTime, data.skin.pull[side] + data.skin.bulge[side]);
}

// Takes a glass's edges on to the frame being painted
void LiquidGlassEffect::stepSkin(EffectWindow *w, BlurEffectData &data)
{
    // docks and tooltips keep still: the one is always there, the others come and go all the time. Nor does any glass
    // wobble with animations off
    const bool still = w->isDock() || w->isTooltip() || effects->animationTimeFactor() <= 0;
    data.skin.step(glassOf(w, data), m_frameTime, data.bubble, {.stretch = still ? 0 : m_settings.shape.stretch, .merges = isPopup(w) && m_settings.shape.merge > 0});
}

// Glass next to one that's being drawn
struct NextGlass
{
    const EffectWindow *window; // (none: the screen's edge)
    const BlurEffectData *info;
    RectF glass;
    double gap; // between them
    double facing; // how wide they face each other
    bool sideways; // side by side, not one above the other
    double joined; // 0..1
    int over = 0; // 1: the one being drawn splits off that; 2: that one off this; and then
    LiquidGlassNeck neck; // is LiquidGlassBubble::neck()
};

// All there is past one side of the screen, for what splits off its edge
static RectF pastScreen(const RectF &screen, int side)
{
    const double far = 4000, off = s_splitEdge;
    switch (side) {
    case 0:
        return RectF(QPointF(screen.left() - far, screen.top() - far), QPointF(screen.left() - off, screen.bottom() + far));
    case 1:
        return RectF(QPointF(screen.left() - far, screen.top() - far), QPointF(screen.right() + far, screen.top() - off));
    case 2:
        return RectF(QPointF(screen.right() + off, screen.top() - far), QPointF(screen.right() + far, screen.bottom() + far));
    default:
        return RectF(QPointF(screen.left() - far, screen.bottom() + off), QPointF(screen.right() + far, screen.bottom() + far));
    }
}

// How a window's glass is drawn in this frame, if it's a Liquid Glass surface: a Plasma frame (no decoration) whose
// corners its mask rounds off, or a panel, which docked may have none. `blurShape`: what's blurred behind it, on the
// desktop.
std::optional<LiquidGlassPlan> LiquidGlassEffect::planGlass(const RenderViewport &viewport, EffectWindow *w, BlurEffectData &info, const RegionF &blurShape, const Region &deviceRegion, const WindowPaintData &data)
{
    LiquidGlassPlan plan{.data = &info, .frame = blurShape.boundingRect()};
    const bool glassy = m_settings.glass() && m_bevelPass && w->window()->borderRadius().isNull();
    if (glassy) {
        plan.corners = liquidGlassCorners(blurShape, plan.frame);
    }
    if (!glassy || (plan.corners.isNull() && !w->isDock())) {
        dropWindowTexture(info);
        return std::nullopt;
    }
    plan.frosted = m_settings.frosted;
    plan.opacity = w->opacity() * data.opacity();
    info.corners = plan.corners;

    // while it's a bubble the glass is only part of its frame, or outside that, joined to the panel or the screen's
    // edge it splits off; and a panel has whatever does that to it
    const RectF &frame = plan.frame;
    const Rect frameRect = frame.rounded();
    const LiquidGlassBubble &bubble = info.bubble;
    const bool bubbling = bubble.way != LiquidGlassBubble::Still;
    const RectF glass = plan.glass = bubbling ? bubble.box(frame, m_frameTime) : frame;
    // (the middle of the glass has the window's here in it: its own, but while it grows into a window that has grown)
    plan.middle = bubbling ? bubble.home(frame, m_frameTime).center() : frame.center();
    plan.area = frameRect;

    QList<NextGlass> nextTo;
    // how far each of its edges may come out, for what's next to it (left, top, right, bottom; logical px)
    QVector4D room(1000, 1000, 1000, 1000);
    if (w->isDock() && m_windowPass) {
        for (auto &[other, theirs] : m_windows) {
            if (nextTo.size() < 3 && theirs.bubble.source == w && theirs.bubble.splits && theirs.bubble.way != LiquidGlassBubble::Still && !theirs.corners.isNull()) {
                stepSkin(other, theirs);
                nextTo.append(NextGlass{other, &theirs, glassOf(other, theirs), 0, 0, false, 1, 2, neckOf(other, theirs)});
            }
        }
    }
    // The glass has a shape of its own: the window is drawn into a texture and bent to it (drawShaped()). While
    // that moves it may reach past the window's frame, over its shadow, so it takes the background there too, if
    // all of that is being painted (it's fetched afresh; else for this frame it ends at the frame). Never past
    // the screen's edge: there's nothing to fetch.
    plan.shaped = m_windowPass && (!nextTo.isEmpty() || (!plan.corners.isNull() && (bubbling || m_settings.shape != GlassSettings::Shape{0, 0, 0})))
        && data.xScale() == 1 && data.yScale() == 1 && data.rotationAngle() == 0;
    if (plan.shaped) {
        LiquidGlassSkin &skin = info.skin;
        const QPointF shift(data.xTranslation(), data.yTranslation());
        if (m_frameTime > skin.shiftTime) {
            const double since = m_frameTime - skin.shiftTime;
            skin.shiftSpeed = skin.shiftTime >= 0 && since < 0.1 ? (shift - skin.shift) / since : QPointF();
            skin.shift = shift;
            skin.shiftTime = m_frameTime;
        }
        skin.opacity = plan.opacity;
        stepSkin(w, info);
        bool reaches = skin.live;
        const bool splitting = bubbling && bubble.splits;
        if (splitting) {
            const auto source = m_windows.find(bubble.source);
            const bool panel = bubble.source && source != m_windows.end();
            const RectF from = panel ? glassOf(source->first, source->second) : w->screen() ? pastScreen(w->screen()->geometryF(), bubble.side) : RectF();
            nextTo.append(NextGlass{panel ? source->first : nullptr, panel ? &source->second : nullptr, from, 0, 0, false, 1, 1, neckOf(w, info)});
        }
        if (isPopup(w) && !w->isDeleted() && (m_settings.shape.merge > 0 || skin.live)) {
            // the popups next to it: while either has just come or moved, they're joined, or else ([Shape] merge 0)
            // keep clear of each other however they wobble
            for (auto &[other, theirs] : m_windows) {
                if (nextTo.size() == (splitting ? 3 : 2)) {
                    break;
                }
                if (other == w || !isPopup(other) || other->isDeleted() || !other->isVisible() || other->screen() != w->screen() || theirs.corners.isNull()) {
                    continue;
                }
                stepSkin(other, theirs);
                const RectF next = glassOf(other, theirs);
                const double apartX = std::max(next.left() - glass.right(), glass.left() - next.right());
                const double apartY = std::max(next.top() - glass.bottom(), glass.top() - next.bottom());
                const double gap = std::max(apartX, apartY), facing = -std::min(apartX, apartY);
                if (gap < 0 || gap > s_neckReach || facing < 40) {
                    continue;
                }
                if (m_settings.shape.merge <= 0) {
                    const int edge = apartX > apartY ? (next.left() >= glass.right() ? 2 : 0) : (next.top() >= glass.bottom() ? 3 : 1);
                    room[edge] = std::min(room[edge], float(std::max(gap / 2 - s_skinClear, 0.5)));
                    continue;
                }
                // as far as both are there to be seen: they fade in as they come
                const double seen = theirs.bubble.way == LiquidGlassBubble::Still ? theirs.skin.opacity : other->opacity() * theirs.bubble.opacity(m_frameTime);
                const double joined = m_settings.shape.merge * smoothStep(0, 1, std::max(skin.sticky, theirs.skin.sticky))
                    * smoothStep(0.3, 1, std::min(skin.opacity, seen));
                nextTo.append(NextGlass{other, &theirs, next, gap, facing, apartX > apartY, joined});
                if (joined > 0) {
                    reaches = true;
                    other->addRepaintFull();
                }
            }
        }
        if (reaches) {
            w->addRepaintFull();
            Rect reach = splitting ? bubble.reach(frame).rounded() : frameRect.adjusted(-s_shapeMargin, -s_shapeMargin, s_shapeMargin, s_shapeMargin);
            if (const LogicalOutput *output = w->screen()) {
                reach = reach.intersected(output->geometryF().rounded());
            }
            if (!reach.isEmpty() && (deviceRegion == Region::infinite() || deviceRegion.contains(viewport.mapToDeviceCoordinates(reach).rounded()))) {
                plan.area = reach.united(frameRect); // it may be partly off the screen itself, sliding in
            }
        }
        plan.beyond = splitting ? 1 - bubble.settled(m_frameTime) : 0;
        for (const NextGlass &n : std::as_const(nextTo)) {
            if (n.over == 0) {
                plan.beyond = std::max(plan.beyond, n.joined);
            }
        }
    } else {
        dropWindowTexture(info);
    }
    plan.background = plan.area.scaled(viewport.scale()).rounded();

    // The bevel (on thin glass it's narrower), and the outline it follows: the blur region's bounding box with its rounded
    // corners, or the glass's own shape
    const float scale = viewport.scale();
    QVector4D &bevel = plan.bevel = plan.frosted ? plan.frosted->bevel : m_settings.bevel;
    if (const qreal thin = s_thinBevel * std::min(glass.width(), glass.height()); bevel.x() > thin) {
        bevel.setY(bevel.y() * thin / bevel.x());
        bevel.setX(thin);
    }
    const auto boxOf = [&](const RectF &rect, bool still, float left, float top, float right, float bottom) {
        // (a bubble's would jitter, rounded)
        const RectF box = (still ? RectF(rect.rounded()).scaled(scale).rounded() : rect.scaled(scale)).translated(-QPointF(plan.background.topLeft()));
        return QVector4D(box.x() + (box.width() + right - left) / 2, box.y() + (box.height() + bottom - top) / 2,
                         (box.width() + left + right) / 2, (box.height() + top + bottom) / 2);
    };
    // Where it meets the screen's edge (a docked panel), the glass runs on past it: the outline is moved
    // out beyond the bevel there, so the bevel only shows along the edges that face the screen
    const auto ownBox = [&](const RectF &rect, bool still) {
        float left = 0, top = 0, right = 0, bottom = 0;
        if (const LogicalOutput *output = w->screen()) {
            const RectF screen = output->geometryF();
            const float out = (bevel.x() + 1) * scale;
            left = rect.left() <= screen.left() + 0.5 ? out : 0;
            top = rect.top() <= screen.top() + 0.5 ? out : 0;
            right = rect.right() >= screen.right() - 0.5 ? out : 0;
            bottom = rect.bottom() >= screen.bottom() - 0.5 ? out : 0;
        }
        return boxOf(rect, still, left, top, right, bottom);
    };
    const auto cornersOf = [&](const LiquidGlassBubble &bubble, const BorderRadius &corners, const RectF &box) {
        return (bubble.way == LiquidGlassBubble::Still ? corners : bubbleCorners(corners, box, bubble, m_frameTime, m_settings.shape.soft)).scaled(scale).toVector();
    };
    plan.frameBox = ownBox(frame, true);
    plan.frameCorners = plan.corners.scaled(scale).toVector();
    LiquidGlassOutline &outline = plan.outline;
    // (a bubble ends on the very px the frame is rounded to)
    outline.own = {bubbling ? ownBox(glass, false) + (plan.frameBox - ownBox(frame, false)) * float(bubble.settled(m_frameTime)) : plan.frameBox, cornersOf(bubble, plan.corners, glass), QVector4D(), QVector4D()};
    if (plan.shaped) {
        outline.soft = m_settings.shape.soft;
        QVector4D pull = info.skin.pull, bulge = info.skin.bulge;
        for (int i = 0; i < 4; ++i) {
            // (the nearer it gets to that the less it gives)
            if (const float out = std::max(pull[i], pull[i] + bulge[i]); out > 0.1) {
                const float gives = room[i] * std::tanh(out / room[i]) / out;
                pull[i] *= gives;
                bulge[i] *= gives;
            }
        }
        outline.own.pull = pull * scale;
        outline.own.bulge = bulge * scale;
    }
    for (const NextGlass &n : std::as_const(nextTo)) {
        const int i = outline.nexts++;
        outline.joined = outline.joined || n.joined > 0;
        if (n.over) {
            const double from = n.neck.sideways ? plan.area.y() : plan.area.x();
            outline.neck[i] = QVector4D(n.neck.strength * scale, (n.neck.middle - from) * scale, n.neck.fall * scale, n.neck.sideways ? 1 : 0);
            outline.level[i] = n.neck.level * scale;
            const int side = (n.over == 1 ? bubble : n.info->bubble).side;
            outline.over[i] = side < 2 ? -n.over : n.over;
            if (n.over == 1) {
                outline.next[i] = {n.window ? ownBox(n.glass, true) : boxOf(n.glass, false, 0, 0, 0, 0), n.window ? n.info->corners.scaled(scale).toVector() : QVector4D(), QVector4D(), QVector4D()};
            } else {
                outline.next[i] = {boxOf(n.glass, false, 0, 0, 0, 0), cornersOf(n.info->bubble, n.info->corners, n.glass), n.info->skin.pull * scale, n.info->skin.bulge * scale};
            }
            continue;
        }
        const LiquidGlassSkin &skin = n.info->skin;
        const double middle = n.sideways ? (std::max(glass.top(), n.glass.top()) + std::min(glass.bottom(), n.glass.bottom())) / 2 - plan.area.y()
                                         : (std::max(glass.left(), n.glass.left()) + std::min(glass.right(), n.glass.right())) / 2 - plan.area.x();
        outline.next[i] = {boxOf(n.glass, n.info->bubble.way == LiquidGlassBubble::Still, 0, 0, 0, 0), cornersOf(n.info->bubble, n.info->corners, n.glass), skin.pull * scale, skin.bulge * scale};
        // halfway between them they meet once it's twice the gap
        outline.neck[i] = QVector4D(n.joined * (2 * n.gap + 24) * scale, middle * scale, s_neckWidth * n.facing * scale, n.sideways ? 1 : 0);
        outline.share[i] = w < n.window ? 0.01 : -0.01;
    }
    // a docked panel has no rim
    plan.rim = m_rimPass && m_settings.rim.strength > 0 && !plan.corners.isNull();
    if (!plan.rim) {
        info.litFrom.reset();
    }
    return plan;
}

// Without a shape of its own the window draws itself
void LiquidGlassEffect::dropWindowTexture(BlurEffectData &info)
{
    if (info.windowTexture) {
        info.windowFramebuffer.reset();
        info.windowTexture.reset();
        info.windowEffect = ItemEffect();
    }
}

} // namespace KWin
