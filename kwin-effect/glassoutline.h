/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// A Liquid Glass surface's outline (plasma-glass), and the shaders that draw to it: what shaders/outline.glsl takes.
#pragma once

#include "core/rect.h"
#include "core/region.h"
#include "glassmotion.h"
#include "opengl/glshader.h"
#include "scene/borderradius.h"

#include <QVector2D>
#include <QVector3D>
#include <QVector4D>

#include <memory>
#include <string_view>
#include <unordered_map>

namespace KWin
{

/// device px from the top left of the background it's drawn on
struct LiquidGlassOutline
{
    struct Shape
    {
        QVector4D box; // centre and half size
        QVector4D corners;
        QVector4D pull;
        QVector4D bulge;
    };
    Shape own;
    float soft = 0;
    int nexts = 0;
    bool joined = false; // to any of them, now; if not, only its shadow has to mind them
    Shape next[3];
    QVector4D neck[3];
    QVector2D ends[3]; // how much room its foot has to either side
    QVector3D level;
    QVector3D share;
    QVector3D over; // 1: it splits off that one; 2: that one splits off it (below 0: to the left of it or above)
};

/// The corners a Liquid Glass frame rounds off a blur shape, by their radii (none: it's not one)
BorderRadius liquidGlassCorners(const RegionF &shape, const RectF &bounds);

/// The corners a bubble's glass has in `box`, at time `at`
BorderRadius bubbleCorners(const BorderRadius &frame, const RectF &box, const LiquidGlassBubble &bubble, double at, double soft);

/// One of the glass's shaders, its uniforms set by name (each looked up once)
class GlassPass
{
public:
    /// shaders/ files; `outline.glsl` is pasted in where they include it (KWin's own #include only finds KWin's files)
    bool load(const QString &vertexFile, const QString &fragmentFile);
    explicit operator bool() const
    {
        return m_shader != nullptr;
    }
    GLShader *shader() const
    {
        return m_shader.get();
    }
    template<typename T>
    void set(const char *name, const T &value)
    {
        m_shader->setUniform(location(name), value);
    }
    /// with the first `count` of the glasses next to it
    void set(const LiquidGlassOutline &outline, int count);

private:
    int location(std::string_view name);
    std::unique_ptr<GLShader> m_shader;
    std::unordered_map<std::string_view, int> m_locations; // (the names are literals)
};

} // namespace KWin
