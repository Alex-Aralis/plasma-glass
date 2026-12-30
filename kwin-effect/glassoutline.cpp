/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glassoutline.h"

#include "opengl/glshadermanager.h"

#include <QFile>

#include <algorithm>
#include <cmath>

namespace KWin
{

// the largest corner radius read off a blur region (logical px)
static constexpr qreal s_liquidGlassMaxRadius = 48;
// how round the corners are that a drop stands on what it splits off with, where the frame has none (logical px)
static constexpr double s_splitCorner = 12;

// The corners a Liquid Glass frame rounds off a blur shape, by their radii (none: it's not one). A quarter
// circle of radius r leaves r² (1 - π/4) of the square it's in out of the shape, so what the shape leaves
// out of a square at each corner gives that corner's radius, whichever frame it is. But Plasma's masks take in every
// pixel the frame touches, so along the corner they leave out about 0.8 r less than that: without it, 16 px measured
// 14 and 26 came to 24, and the glass's outline ran a pixel outside the frame's own edge all round the corner.
BorderRadius liquidGlassCorners(const RegionF &shape, const RectF &bounds)
{
    const qreal side = std::min({s_liquidGlassMaxRadius, bounds.width() / 2, bounds.height() / 2});
    const auto radius = [&](qreal x, qreal y) {
        const RectF square(x, y, side, side);
        qreal covered = 0;
        for (const RectF &rect : shape.rects()) {
            if (const RectF in = rect.intersected(square); !in.isEmpty()) {
                covered += in.width() * in.height();
            }
        }
        const qreal out = std::max(side * side - covered, 0.0), whole = 1 - M_PI / 4, touched = 0.8;
        return out < 1 ? 0.0 : std::min((touched + std::sqrt(touched * touched + 4 * whole * out)) / (2 * whole), side);
    };
    return BorderRadius(radius(bounds.left(), bounds.top()), radius(bounds.right() - side, bounds.top()),
                        radius(bounds.right() - side, bounds.bottom() - side), radius(bounds.left(), bounds.bottom() - side));
}

// The corners a bubble's glass has in `box`: round while it's small, the frame's as it opens (where that's square,
// against the screen's edge or a panel, it always is). One that splits off something is round all over while it
// isn't there yet, but for the corners it stands on that with: those are tight till the neck's sides move in past
// them, or it would draw in above its foot
BorderRadius bubbleCorners(const BorderRadius &frame, const RectF &box, const LiquidGlassBubble &bubble, double at, double soft)
{
    // (shaders/outline.glsl makes a radius of this a circle, at that softness)
    const double round = std::min(box.width(), box.height()) / 2 * 0.292893 / (0.292893 + 0.05 * soft);
    const QSizeF open = bubble.open(at);
    const double t = smoothStep(0.1, 1, std::min(open.width(), open.height()));
    const double past = bubble.splits ? smoothStep(0, 0.35, bubble.closed(at)) : 0;
    // (each is between two sides)
    const auto corner = [&](double radius, int one, int other) {
        if (bubble.splits && (bubble.side == one || bubble.side == other)) {
            const double tight = std::min(radius > 0 ? radius : s_splitCorner * (1 - t), s_splitCorner);
            return std::min(tight + (radius - tight) * past, round);
        }
        return radius > 0 || bubble.splits ? round + (radius - round) * t : 0;
    };
    return BorderRadius(corner(frame.topLeft(), 0, 1), corner(frame.topRight(), 1, 2), corner(frame.bottomRight(), 2, 3), corner(frame.bottomLeft(), 3, 0));
}


bool GlassPass::load(const QString &vertexFile, const QString &fragmentFile)
{
    const auto read = [](const QString &name) {
        QFile file(QStringLiteral(PLASMA_GLASS_SHADERS) + name);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    const QByteArray vertex = read(vertexFile), outline = read(QStringLiteral("outline.glsl"));
    QByteArray fragment = read(fragmentFile);
    if (vertex.isEmpty() || outline.isEmpty() || fragment.isEmpty()) {
        return false;
    }
    fragment.replace("#include \"outline.glsl\"", outline);
    m_shader = ShaderManager::instance()->generateCustomShader(ShaderTrait::MapTexture, vertex, fragment);
    return m_shader != nullptr;
}

int GlassPass::location(std::string_view name)
{
    const auto [it, isNew] = m_locations.try_emplace(name, -1);
    if (isNew) {
        it->second = m_shader->uniformLocation(name.data());
    }
    return it->second;
}

void GlassPass::set(const LiquidGlassOutline &outline, int count)
{
    static constexpr const char *names[][4] = {{"nextBox[0]", "nextRadius[0]", "nextPull[0]", "nextBulge[0]"},
                                               {"nextBox[1]", "nextRadius[1]", "nextPull[1]", "nextBulge[1]"},
                                               {"nextBox[2]", "nextRadius[2]", "nextPull[2]", "nextBulge[2]"}};
    static constexpr const char *necks[] = {"neck[0]", "neck[1]", "neck[2]"}, *ends[] = {"ends[0]", "ends[1]", "ends[2]"};
    set("box", outline.own.box);
    set("cornerRadius", outline.own.corners);
    set("pull", outline.own.pull);
    set("bulge", outline.own.bulge);
    set("soft", outline.soft);
    set("nexts", count);
    set("share", outline.share);
    set("over", outline.over);
    set("level", outline.level);
    for (int i = 0; i < count; ++i) {
        set(names[i][0], outline.next[i].box);
        set(names[i][1], outline.next[i].corners);
        set(names[i][2], outline.next[i].pull);
        set(names[i][3], outline.next[i].bulge);
        set(necks[i], outline.neck[i]);
        set(ends[i], outline.ends[i]);
    }
}

} // namespace KWin
