/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "liquidglass.h"

#include "effect/effecthandler.h"
#include "input_event.h"
#include "window.h"

#include <chrono>
#include <cmath>

namespace KWin
{

// how fast the light on the rim closes in on the pointer (1/s)
static constexpr double s_lightFollow = 22;

// An input event's time in s, as the device took it (libinput's clock is the monotonic one too), so events
// KWin handles in a batch keep their spacing; now, if it's far off (a device that gives none, or a clock that's stepped)
static double eventTime(std::chrono::microseconds timestamp)
{
    const double now = glassNow();
    const double t = std::chrono::duration<double>(timestamp).count();
    return std::abs(t - now) < 0.5 ? std::min(t, now) : now;
}

void LiquidGlassEffect::pointerMotion(PointerMotionEvent *event)
{
    // how often the pointer reports while it moves (a press's lag starts by allowing for one report's wait)
    const double time = eventTime(event->timestamp);
    if (const double gap = time - m_lastMotion; gap > 0 && gap < 0.05) {
        m_liquid.pointerInterval += (gap - m_liquid.pointerInterval) * 0.1; // (about: a moving average)
    }
    m_lastMotion = time;
    if (m_settings.rim.followPointer && m_settings.rim.strength > 0 && m_settings.glass()) {
        // the light on the rims goes after it: the glass that shows it differently is drawn again (all of it is
        // blurred again for that, so only as far as it's to be seen)
        if (std::abs(m_lightX.x - m_lightX.target) + std::abs(m_lightY.x - m_lightY.target) < 0.5) {
            m_lightTime = std::max(m_lightTime, glassNow()); // it stood still: it sets off now, not at the last frame
        }
        m_lightX.target = event->position.x();
        m_lightY.target = event->position.y();
        const EffectWindow *active = effects->activeWindow();
        for (auto &[w, data] : m_windows) {
            if (!data.litFrom || w->isDeleted() || !w->isVisible() || w->isMinimized() || !w->isOnCurrentDesktop()) {
                continue;
            }
            if (w->isDock() && active && active->isFullScreen() && active->screen() == w->screen()) {
                continue; // beneath it
            }
            if (rimChanges(w->frameGeometry(), *data.litFrom, event->position)) {
                relight(w, data);
            }
        }
    }
    // dragged: the press follows the pointer (off the glass, it presses on nothing), the last half second
    // kept for the liquid's steps to place it between
    if (!m_clickWindow || !(event->buttons & Qt::LeftButton)) {
        return;
    }
    const auto it = m_windows.find(m_clickWindow);
    if (it == m_windows.end() || it->second.pool.click.down < 0 || it->second.pool.click.up >= 0) {
        return;
    }
    auto &path = it->second.pool.click.path;
    const double t = std::max(time, path.back().first);
    if (t - path.back().first > 0.02) {
        // the first report after the pointer stood still: it set off only just before (a mouse reports every
        // 8 ms or sooner while it moves), not all the while since the last
        path.emplace_back(t - 0.008, path.back().second);
        if (GlassLiquid::clickLog()) {
            fprintf(GlassLiquid::clickLog(), "sample %.6f %.3f %.3f\n", path.back().first, path.back().second.x(), path.back().second.y());
        }
    }
    path.emplace_back(t, event->position - it->second.pool.click.origin);
    if (GlassLiquid::clickLog()) {
        fprintf(GlassLiquid::clickLog(), "sample %.6f %.3f %.3f\n", t, path.back().second.x(), path.back().second.y());
    }
    while (path.size() > 2 && path[1].first < t - 0.5) {
        path.pop_front();
    }
}

void LiquidGlassEffect::pointerButton(PointerButtonEvent *event)
{
    if (event->button != Qt::LeftButton) {
        return;
    }
    const double t = eventTime(event->timestamp);
    if (event->state == PointerButtonState::Released) {
        // the press lets go
        if (!m_clickWindow) {
            return;
        }
        if (auto it = m_windows.find(m_clickWindow); it != m_windows.end() && it->second.pool.click.down >= 0 && it->second.pool.click.up < 0) {
            it->second.pool.click.up = std::max(t, it->second.pool.click.path.back().first);
            m_clickWindow->addRepaintFull();
            if (GlassLiquid::clickLog()) {
                fprintf(GlassLiquid::clickLog(), "up %.6f\n", it->second.pool.click.up);
                fflush(GlassLiquid::clickLog());
            }
        }
        m_clickWindow = nullptr;
        return;
    }
    if (!m_settings.glass() || m_settings.liquid.click <= 0 || !m_liquid.works() || !m_bevelPass) {
        return;
    }
    const QPointF pos = event->position;
    // the window the press lands on, the topmost that takes input there (as KWin picks the one the click goes
    // to: windows that let clicks through, such as Spectacle's outline over the screen while it records a
    // region, don't count); it presses on the liquid if that's a Liquid Glass surface (as blur() tells one)
    // and the press is on its glass
    const QList<EffectWindow *> stack = effects->stackingOrder();
    for (auto it = stack.crbegin(); it != stack.crend(); ++it) {
        EffectWindow *w = *it;
        if (w->isDeleted() || !w->isVisible() || w->isMinimized() || !w->isOnCurrentDesktop() || !w->window()->hitTest(pos)) {
            continue;
        }
        const auto data = m_windows.find(w);
        // (not in a whole window: there it's all clicks)
        if (data == m_windows.end() || data->second.sheet || !w->window()->borderRadius().isNull()) {
            return;
        }
        RegionF shape = blurRegion(w);
        shape.translate(w->pos());
        const RectF glass = shape.boundingRect();
        if (!shape.contains(pos) || (liquidGlassCorners(shape, glass).isNull() && !w->isDock())) {
            return;
        }
        auto &click = data->second.pool.click;
        click.down = t;
        click.up = -1;
        click.origin = glass.topLeft();
        click.path = {{t, pos - glass.topLeft()}};
        click.lag = -1;
        click.seen = -1;
        m_clickWindow = w;
        if (GlassLiquid::clickLog()) {
            m_liquid.logged = &data->second.pool;
            fprintf(GlassLiquid::clickLog(), "tuning speed %g damping %g reflection %g shore %g shoreScale %g floor %g floorScale %g click %g clickWidth %g\n",
                    m_settings.liquid.speed, m_settings.liquid.damping, m_settings.liquid.reflection, m_settings.liquid.shore, m_settings.liquid.shoreScale, m_settings.liquid.floor,
                    m_settings.liquid.floorScale, m_settings.liquid.click, m_settings.liquid.clickWidth);
            fprintf(GlassLiquid::clickLog(), "down %.6f %.3f %.3f\n", t, click.path.back().second.x(), click.path.back().second.y());
        }
        w->addRepaintFull();
        return;
    }
}

// The light on the rims closes in on the pointer
void LiquidGlassEffect::stepLight()
{
    if (m_settings.rim.followPointer) {
        // the light closes in on the pointer
        if (m_lightTime < 0) {
            const QPointF pointer = effects->cursorPos();
            m_lightX = {pointer.x(), 0, pointer.x()};
            m_lightY = {pointer.y(), 0, pointer.y()};
            m_lightTime = m_frameTime;
        } else if (m_frameTime > m_lightTime) {
            const double dt = m_frameTime - m_lightTime;
            for (LiquidGlassFollower *f : {&m_lightX, &m_lightY}) {
                f->x = followerAt(*f, dt, s_lightFollow, &f->v);
            }
            m_lightTime = m_frameTime;
        }
    } else {
        m_lightTime = -1;
    }
}

// Whether glass shows light from `to` otherwise than from `from`: as far as it turns, seen from the glass
bool LiquidGlassEffect::rimChanges(const RectF &glass, const QPointF &from, const QPointF &to) const
{
    const double dx = std::max({glass.left() - to.x(), to.x() - glass.right(), 0.0});
    const double dy = std::max({glass.top() - to.y(), to.y() - glass.bottom(), 0.0});
    return std::hypot(to.x() - from.x(), to.y() - from.y()) > 0.005 * (std::hypot(dx, dy) + 80);
}

} // namespace KWin
