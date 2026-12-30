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
// The volume's popup: how far off the panel or the screen's top it sits (logical px), how much faster it comes and goes than others (it's gone
// again in two seconds), and how far its liquid is thrown at each step (logical px: LiquidGlassPool::nudge), and how
// fast the end it runs to sets out (px/s)
static constexpr double s_osdGap = 14;
static constexpr double s_osdSpeed = 1.5;
static constexpr double s_osdNudge = 70;
static constexpr double s_osdBulge = 110;
// The corners of a settings window's menus and tooltips (logical px), if the window's own aren't smaller still
static constexpr double s_menuRadius = 12;

// A menu, a list or a tooltip some window opens. Plasma's own tooltips say that's what they are, and aren't one
static bool isMenu(const EffectWindow *w)
{
    return w->isPopupWindow() && !w->isTooltip() && !w->internalWindow();
}

// A notification's popup: they come and go beside each other
static bool isPopup(const EffectWindow *w)
{
    return w->isNotification() || w->isCriticalNotification();
}

// Whether a window comes and goes as a drop of glass: those KWin slides in from the screen's edge (notifications' popups,
// and what asks for it: the launcher's and the tray's), KRunner's, which it slides or scales, by where that's
// set to show, and the volume's (and brightness's, ...), which it fades. Not panels: they only hide behind the edge
bool LiquidGlassEffect::bubbles(EffectWindow *w) const
{
    if (w->isDock()) {
        return false;
    }
    if (isPopup(w) || w->isOnScreenDisplay() || w->windowClass().contains(QLatin1String("krunner"))) {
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
    if (w->isOnScreenDisplay()) {
        return m_settings.osd == GlassSettings::Osd::Third || m_settings.osd == GlassSettings::Osd::Top ? 1 : 3;
    }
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

// The panel along the bottom (or the top) of a window's screen, if it's to be seen: a full-screen window covers it
std::optional<RectF> LiquidGlassEffect::panelAcross(const EffectWindow *w, bool top) const
{
    const EffectWindow *active = effects->activeWindow();
    if (!w->screen() || (active && active->isFullScreen() && active->screen() == w->screen())) {
        return std::nullopt;
    }
    const RectF screen = w->screen()->geometryF();
    for (const auto &[other, info] : m_windows) {
        if (!other->isDock() || other->isDeleted() || !other->isVisible() || other->screen() != w->screen()) {
            continue;
        }
        const RectF panel = glassOf(other, info);
        const bool there = top ? panel.bottom() < screen.center().y() : panel.top() > screen.center().y();
        if (panel.width() > panel.height() && there && panel.left() < screen.center().x() && panel.right() > screen.center().x()) {
            return panel;
        }
    }
    return std::nullopt;
}

// The volume's popup goes where it's set to: KWin has it two thirds down the screen. (By the panel only where there's one
// to be seen)
void LiquidGlassEffect::seatOsd(EffectWindow *w)
{
    const RectF frame = w->frameGeometry();
    if (m_settings.osd == GlassSettings::Osd::Kde || !m_settings.glass() || !w->screen() || frame.isEmpty()) {
        return;
    }
    const RectF screen = w->screen()->geometryF();
    const double middle = screen.center().x() - frame.width() / 2;
    QPointF to;
    if (m_settings.osd == GlassSettings::Osd::Third) {
        to = QPointF(middle, screen.top() + screen.height() / 3 - frame.height() / 2);
    } else if (m_settings.osd == GlassSettings::Osd::Top) {
        const std::optional<RectF> panel = panelAcross(w, true);
        to = QPointF(middle, (panel ? panel->bottom() : screen.top()) + s_osdGap);
    } else if (const std::optional<RectF> panel = panelAcross(w, false)) {
        to = QPointF(middle, panel->top() - s_osdGap - frame.height());
    } else {
        return;
    }
    to = QPointF(std::round(to.x()), std::round(to.y()));
    // (this comes again for the move it makes, and KWin may have put it on whole pixels meanwhile)
    if ((frame.topLeft() - to).manhattanLength() >= 1.5) {
        w->window()->move(to);
    }
}

// Whether a window that comes as a drop splits off something, not swells up where it is
bool LiquidGlassEffect::splitsOff(const EffectWindow *w) const
{
    if (m_settings.arrive != GlassSettings::Arrive::Split) {
        return false;
    }
    return !w->isOnScreenDisplay() || (m_settings.osd != GlassSettings::Osd::Kde && (m_settings.osd != GlassSettings::Osd::Panel || panelAcross(w, false)));
}

// The volume's popup shows a new level: its liquid is thrown that way
void LiquidGlassEffect::slotLevelShown(const QString &icon, int level, int most)
{
    const QString what = icon.section(QLatin1Char('-'), 0, 1); // (audio-volume-low, audio-volume-high ...)
    const auto was = m_levels.constFind(what);
    const int way = was == m_levels.constEnd() ? 0 : level > *was || (level == *was && level >= most) ? 1 : -1;
    m_levels.insert(what, level);
    for (auto &[w, data] : m_windows) {
        if (way && w->isOnScreenDisplay() && !w->isDeleted()) {
            data.pool.nudge = way * s_osdNudge;
            // and that end of the glass bulges out under it
            const int end = way > 0 ? 2 : 0;
            data.skin.edges[end].v += way * s_osdBulge * m_settings.shape.stretch;
            data.skin.middles[end].v += 1.6 * way * s_osdBulge * m_settings.shape.stretch;
            w->addRepaintFull();
        }
    }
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
    if (frame.isEmpty() || !m_settings.frameWith(liquidGlassCorners(region, region.boundingRect()), false)) {
        return;
    }
    LiquidGlassBubble &bubble = data.bubble;
    bubble.way = LiquidGlassBubble::Rising;
    bubble.since = m_frameTime;
    bubble.follow(frame, m_frameTime);
    bubble.bubbles = true;
    bubble.tuning = m_settings.tuning;
    if (w->isOnScreenDisplay()) {
        bubble.tuning.speed *= s_osdSpeed;
    }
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
    bubble.splits = splitsOff(w);
    bubble.stacked = isPopup(w);
    if (bubble.splits) {
        findSource(w, frame, bubble);
        effects->addRepaint(bubble.reach(frame));
    }
    // opened again before it had gone (it's a new window then): that goes on from where it is, its liquid too
    for (auto &[old, info] : m_windows) {
        if (!m_sinking.contains(old) || info.bubble.gone || isPopup(w) || old->windowClass() != w->windowClass() || old->isAppletPopup() != w->isAppletPopup()
            || old->isOnScreenDisplay() != w->isOnScreenDisplay() || info.bubble.splits != bubble.splits || info.bubble.side != bubble.side) {
            continue;
        }
        const RectF was = frameOf(old, info);
        const bool upright = bubble.side % 2;
        const auto near = [](double a, double b) {
            return std::abs(a - b) < 3;
        };
        if (upright ? near(was.center().x(), frame.center().x()) && (near(was.top(), frame.top()) || near(was.bottom(), frame.bottom()))
                    : near(was.center().y(), frame.center().y()) && (near(was.left(), frame.left()) || near(was.right(), frame.right()))) {
            bubble.takeOver(info.bubble, m_frameTime);
            bubble.follow(frame, m_frameTime);
            data.skin = info.skin;
            data.pool = std::exchange(info.pool, {});
            info.bubble.gone = true;
            break;
        }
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
    if (const bool splits = splitsOff(w); bubble.way == LiquidGlassBubble::Still && splits != bubble.splits) {
        bubble.splits = splits; // set otherwise since it came
        bubble.side = sideOf(w, frameOf(w, it->second));
    }
    bubble.from = bubble.open(now);
    bubble.turned = bubble.on(now);
    bubble.turnedGrowing = bubble.growing(now);
    if (bubble.way == LiquidGlassBubble::Still) {
        const double speed = w->isOnScreenDisplay() ? s_osdSpeed : 1;
        bubble.tuning = m_settings.tuning; // (still on its way, it goes back as it came)
        bubble.tuning.speed *= speed;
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

// How much room there is for the foot of what splits off past either of its sides (to the left or above, and to the right
// or below), `side` being the one of the drop `source` is at: it lands where that is straight, less and less of it as the
// drop's side comes over the rounding of its corners, and never off the screen
static QVector2D footRoom(const RectF &drop, int side, const RectF &source, const BorderRadius &corners, double soft, const RectF &screen)
{
    const auto room = [&](double toEnd, double radius, double toScreen) {
        // (as far as outline.glsl's softBox() has a corner reach)
        const double round = std::min({radius * (1 + 1.15 * soft), source.width() / 2, source.height() / 2});
        const double straight = toEnd <= 0 ? 0 : toEnd < 2 * round ? toEnd * toEnd / (4 * round) : toEnd - round;
        return float(std::clamp(toScreen, 0.0, straight));
    };
    if (side % 2) {
        const bool below = side == 3;
        return QVector2D(room(drop.left() - source.left(), below ? corners.topLeft() : corners.bottomLeft(), drop.left() - screen.left()),
                         room(source.right() - drop.right(), below ? corners.topRight() : corners.bottomRight(), screen.right() - drop.right()));
    }
    const bool after = side == 2;
    return QVector2D(room(drop.top() - source.top(), after ? corners.topLeft() : corners.topRight(), drop.top() - screen.top()),
                     room(source.bottom() - drop.bottom(), after ? corners.bottomLeft() : corners.bottomRight(), screen.bottom() - drop.bottom()));
}

// Corners read off a blur region aren't quite the style's own: those, then
static BorderRadius snapped(const BorderRadius &corners, const GlassSettings::Frame &style)
{
    const auto one = [&style](double r) {
        return style.isRadius(r) ? style.radius : r;
    };
    return BorderRadius(one(corners.topLeft()), one(corners.topRight()), one(corners.bottomRight()), one(corners.bottomLeft()));
}

// Whether a window is a sheet of glass as a whole: a settings window ([Windows] glass), or a menu, a list or a tooltip
// one opens. The former has a title bar, or would if the user hadn't taken it off (a window rule, or while it's maximized);
// the latter is a Wayland popup. What else Plasma shows (a panel, a launcher, a tooltip of its own) comes with glass
bool LiquidGlassEffect::isSheet(EffectWindow *w) const
{
    if (!m_settings.glass() || !m_bevelPass || !m_sheetPass || m_settings.papers.isEmpty() || w->isFullScreen() || !m_settings.isSheet(w->windowClass())) {
        return false;
    }
    if (isMenu(w)) {
        return true;
    }
    return (w->isNormalWindow() || w->isDialog()) && (w->decoration() || w->window()->noBorder() || w->window()->maximizeMode() == MaximizeFull);
}

// A sheet's corners, and which of its sides (left, top, right, bottom) lie against the screen's or a panel's edge: it's
// maximized or tiled there, and has neither corners nor a rim
BorderRadius LiquidGlassEffect::sheetCorners(const EffectWindow *w, const RectF &frame, double zoom, bool (&flush)[4]) const
{
    if (w->window()->maximizeMode() != MaximizeRestore || w->window()->quickTileMode() != QuickTileMode(QuickTileFlag::None)) {
        const RectF room = effects->clientArea(MaximizeArea, w);
        flush[0] = std::abs(frame.left() - room.left()) < 1;
        flush[1] = std::abs(frame.top() - room.top()) < 1;
        flush[2] = std::abs(frame.right() - room.right()) < 1;
        flush[3] = std::abs(frame.bottom() - room.bottom()) < 1;
    }
    const double radius = (isMenu(w) ? std::min(s_menuRadius, m_settings.sheets.radius) : m_settings.sheets.radius) * zoom;
    const auto corner = [&](int one, int other) {
        return flush[one] || flush[other] ? 0 : radius;
    };
    return BorderRadius(corner(0, 1), corner(1, 2), corner(2, 3), corner(3, 0));
}

// How a window's glass is drawn in this frame, if it's a Liquid Glass surface: a Plasma frame (no decoration) whose
// corners its mask rounds off, or a panel, which docked may have none; or a whole window (isSheet()). `blurShape`: what's
// blurred behind it, on the desktop.
std::optional<LiquidGlassPlan> LiquidGlassEffect::planGlass(const RenderViewport &viewport, EffectWindow *w, BlurEffectData &info, const RegionF &blurShape, const Region &deviceRegion, const WindowPaintData &data)
{
    LiquidGlassPlan plan{.data = &info, .frame = blurShape.boundingRect(), .sheet = info.sheet};
    const bool sheet = plan.sheet, zoomed = data.xScale() != 1 || data.yScale() != 1;
    const bool glassy = m_settings.glass() && m_bevelPass && (sheet || w->window()->borderRadius().isNull());
    bool flush[4] = {false, false, false, false};
    if (glassy) {
        plan.corners = sheet ? sheetCorners(w, plan.frame, std::min(data.xScale(), data.yScale()), flush) : liquidGlassCorners(blurShape, plan.frame);
    }
    if (!glassy || (plan.corners.isNull() && !w->isDock() && !sheet)) {
        dropWindowTexture(info);
        return std::nullopt;
    }
    plan.frosted = m_settings.frosted;
    plan.style = sheet ? &m_settings.popup : m_settings.frameWith(plan.corners, w->isDock());
    if (!plan.style && info.windowTexture) {
        plan.style = &m_settings.popup; // it was the frame before: it doesn't turn into another's from one to the next
    }
    if (plan.style && !sheet) {
        plan.corners = snapped(plan.corners, *plan.style);
    }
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
    if (sheet) {
        // (its frame may lie between px, and past the screen's edge, where there's nothing behind it)
        plan.area = frame.roundedOut();
        plan.within = plan.area.intersected(viewport.renderRect().rounded());
        if (plan.within.isEmpty()) {
            plan.within = plan.area;
        }
    }

    QList<NextGlass> nextTo;
    // how far each of its edges may come out, for what's next to it (left, top, right, bottom; logical px)
    QVector4D room(1000, 1000, 1000, 1000);
    if (w->isDock() && m_windowPass) {
        for (auto &[other, theirs] : m_windows) {
            if (nextTo.size() < 3 && theirs.bubble.source == w && !theirs.bubble.gone && theirs.bubble.splits && theirs.bubble.way != LiquidGlassBubble::Still && !theirs.corners.isNull()) {
                stepSkin(other, theirs);
                nextTo.append(NextGlass{other, &theirs, glassOf(other, theirs), 0, 0, false, 1, 2, neckOf(other, theirs)});
            }
        }
    }
    // The glass has a shape of its own: the window is drawn into a texture, and from that on glass of that shape
    // (drawShaped()). A docked panel has none, but for what's splitting off it. While that shape moves it may reach past the window's frame, over its shadow, so it takes the background there too, if
    // all of that is being painted (it's fetched afresh; else for this frame it ends at the frame). Never past
    // the screen's edge: there's nothing to fetch.
    plan.shaped = sheet || (m_windowPass && plan.style && (!nextTo.isEmpty() || !plan.corners.isNull()) && !zoomed && data.rotationAngle() == 0);
    if (plan.shaped && !sheet) {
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
    } else if (!sheet) {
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
        const RectF box = (sheet && !zoomed ? RectF(rect.scaled(scale).rounded()) : still && !sheet ? RectF(rect.rounded()).scaled(scale).rounded() : rect.scaled(scale)).translated(-QPointF(plan.background.topLeft()));
        return QVector4D(box.x() + (box.width() + right - left) / 2, box.y() + (box.height() + bottom - top) / 2,
                         (box.width() + left + right) / 2, (box.height() + top + bottom) / 2);
    };
    // Where it meets the screen's edge (a docked panel), the glass runs on past it: the outline is moved
    // out beyond the bevel there, so the bevel only shows along the edges that face the screen
    bool meets = false;
    const auto ownBox = [&](const RectF &rect, bool still) {
        float left = 0, top = 0, right = 0, bottom = 0;
        const float out = (bevel.x() + 1) * scale;
        if (sheet) {
            left = flush[0] ? out : 0;
            top = flush[1] ? out : 0;
            right = flush[2] ? out : 0;
            bottom = flush[3] ? out : 0;
        } else if (const LogicalOutput *output = w->screen()) {
            const RectF screen = output->geometryF();
            left = rect.left() <= screen.left() + 0.5 ? out : 0;
            top = rect.top() <= screen.top() + 0.5 ? out : 0;
            right = rect.right() >= screen.right() - 0.5 ? out : 0;
            bottom = rect.bottom() >= screen.bottom() - 0.5 ? out : 0;
        }
        meets = left + top + right + bottom > 0;
        return boxOf(rect, still, left, top, right, bottom);
    };
    const auto cornersOf = [&](const LiquidGlassBubble &bubble, const BorderRadius &corners, const RectF &box) {
        return (bubble.way == LiquidGlassBubble::Still ? corners : bubbleCorners(corners, box, bubble, m_frameTime, m_settings.shape.soft)).scaled(scale).toVector();
    };
    plan.frameBox = ownBox(frame, true);
    plan.docked = w->isDock() && meets;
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
            const RectF screen = w->screen() ? w->screen()->geometryF() : RectF(-1e5, -1e5, 2e5, 2e5);
            outline.ends[i] = (n.over == 1 ? footRoom(glass, side, n.glass, n.window ? n.info->corners : BorderRadius(), m_settings.shape.soft, screen)
                                           : footRoom(n.glass, side, glass, plan.corners, m_settings.shape.soft, screen)) * scale;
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
    plan.rim = m_rimPass && (m_settings.rim.strength > 0 || m_settings.innerLine > 0) && !plan.corners.isNull();
    if (!plan.rim) {
        info.litFrom.reset();
    }
    return plan;
}

// Without a shape of its own the window draws its glass itself
void LiquidGlassEffect::dropWindowTexture(BlurEffectData &info)
{
    if (info.windowTexture) {
        info.windowFramebuffer.reset();
        info.windowTexture.reset();
        info.windowEffect = ItemEffect();
    }
}

} // namespace KWin
