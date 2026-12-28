/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "liquidglass.h"

#include "core/pixelgrid.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "glasslogging.h"
#include "opengl/glshadermanager.h"
#include "scene/windowitem.h"

#include <cmath>

namespace KWin
{

// The light on the rim (shaders/rim.frag): how high above the glass the pointer's light is, and how near it lights the rim
// whichever way that faces (logical px); how deep the soft band inside the line reaches; how bright the line and the
// band are at most
static constexpr double s_lightHeight = 60;
static constexpr double s_lightNear = 80;
static constexpr double s_rimBand = 7;
static constexpr double s_rimLine = 0.9;
static constexpr double s_rimGlow = 0.2;
// how much of the colour behind the glass the light takes on (0: it's white), and how far in from the rim that is
// (logical px)
static constexpr double s_rimTinge = 0.5;
static constexpr double s_rimBehind = 6;
// what's behind the glass is dimmed from this share of the brightest it may be there (GlassSettings::brightest)
static constexpr double s_dimFrom = 0.78;
// how deep the style's hairline goes in from its frame's edge (logical px): that much follows the outline
static constexpr double s_hairline = 2.5;
// how much of a popup's content still shows at its very top and bottom, where it fades (0..1; the style's headers and
// footers reach there, with a tint no stronger than this)
static constexpr double s_edgeContent = 0.12;

// The parts of deviceRect (device px on the screen) in deviceRegion, but for `hole`, uploaded for drawing as px
// from `origin`: how many vertices they are
std::optional<int> LiquidGlassEffect::uploadRects(const Region &deviceRegion, const Rect &deviceRect, const QPointF &origin, const Rect &hole)
{
    Region region = deviceRegion == Region::infinite() ? Region(deviceRect) : deviceRegion & deviceRect;
    if (!hole.isEmpty()) {
        region -= hole;
    }
    QList<RectF> rects;
    for (const Rect &rect : region.rects()) {
        rects.append(RectF(rect));
    }
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(std::span(GLVertexBuffer::GLVertex2DLayout), sizeof(GLVertex2D));
    if (rects.isEmpty()) {
        return 0;
    }
    const int vertexCount = rects.size() * 6;
    const auto result = vbo->map<GLVertex2D>(vertexCount);
    if (!result) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to map vertex buffer";
        return std::nullopt;
    }
    auto map = *result;
    size_t i = 0;
    for (const RectF &rect : std::as_const(rects)) {
        const RectF r = rect.translated(-origin);
        const QVector2D corners[] = {QVector2D(r.left(), r.top()), QVector2D(r.right(), r.bottom()), QVector2D(r.left(), r.bottom()),
                                     QVector2D(r.left(), r.top()), QVector2D(r.right(), r.top()), QVector2D(r.right(), r.bottom())};
        for (const QVector2D &p : corners) {
            map[i++] = GLVertex2D{.position = p, .texcoord = QVector2D()};
        }
    }
    vbo->unmap();
    return vertexCount;
}

// The frosted background, seen through the glass's bevel: `blurred` at half size, `sharp` as it is, `waves`: what the
// liquid's slope and height are multiplied by to lean the glass and clear it (0: none on top)
void LiquidGlassEffect::drawBevel(const RenderViewport &viewport, LiquidGlassPlan &plan, GLTexture *blurred, GLTexture *sharp, float offset, const QVector2D &waves, int vertexCount, GLVertexBuffer *vbo)
{
    const float scale = viewport.scale();
    const double dispersion = m_settings.rippleDispersion.value_or(m_settings.liquid.aberration);
    QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
    projectionMatrix.translate(plan.background.x(), plan.background.y());

    plan.blurred = blurred;
    ShaderManager::instance()->pushShader(m_bevelPass.shader());
    m_bevelPass.set("modelViewProjectionMatrix", projectionMatrix);
    m_bevelPass.set("colorMatrix", m_colorMatrix);
    m_bevelPass.set("halfpixel", QVector2D(0.5 / blurred->width(), 0.5 / blurred->height()));
    m_bevelPass.set("offset", offset);
    m_bevelPass.set(plan.outline, plan.outline.joined ? plan.outline.nexts : 0);
    m_bevelPass.set("opacity", plan.opacity * plan.opacity);
    m_bevelPass.set("size", QVector2D(plan.background.width(), plan.background.height()));
    m_bevelPass.set("bevel", QVector4D(plan.bevel.x() * scale, plan.bevel.y() * scale, plan.bevel.z() * scale, plan.bevel.w()));
    m_bevelPass.set("sharpUnit", 1);
    m_bevelPass.set("wavesUnit", 2);
    m_bevelPass.set("ripple", QVector3D(waves.x(), waves.y(), waves.x() > 0 ? dispersion * scale : 0));
    QVector2D dim;
    if (const double most = 1 - (1 - m_settings.brightest) * m_settings.dim; plan.style && most < 0.999) {
        // white comes out as that: over / (1 + over / y) is `room` where over is all there is past x
        const double from = s_dimFrom * most, room = most - from, over = 1 - from;
        dim = QVector2D(from, room * over / (over - room));
    }
    m_bevelPass.set("dim", dim);
    // the noise goes with the glass's outline, so it's in here
    GLTexture *noise = ensureNoiseTexture();
    m_bevelPass.set("noiseUnit", 3);
    m_bevelPass.set("noiseSize", noise ? QVector2D(noise->width(), noise->height()) : QVector2D());

    GLTexture *const units[] = {blurred, sharp, waves.x() > 0 ? plan.data->pool.wavesTexture.get() : nullptr, noise};
    for (int i = 3; i >= 0; --i) {
        if (units[i]) {
            glActiveTexture(GL_TEXTURE0 + i);
            units[i]->bind();
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->draw(GL_TRIANGLES, 6, vertexCount);
    glDisable(GL_BLEND);
    for (int i = 3; i >= 0; --i) {
        if (units[i]) {
            glActiveTexture(GL_TEXTURE0 + i);
            units[i]->unbind();
        }
    }
    glActiveTexture(GL_TEXTURE0);
    ShaderManager::instance()->popShader();
}

// The window with its shadow (`window`, logical px), drawn into a texture, if it has changed since; false: it couldn't be
bool LiquidGlassEffect::takeWindow(EffectWindow *w, BlurEffectData &info, const RectF &window, double scale, double crossFade)
{
    const QSize size = (window.size() * scale).toSize();
    if (size.isEmpty()) {
        return false;
    }
    if (!info.windowTexture || info.windowTexture->size() != size) {
        info.windowFramebuffer.reset();
        info.windowTexture = GLTexture::allocate(GL_RGBA8, size);
        if (!info.windowTexture) {
            return false;
        }
        info.windowTexture->setFilter(GL_LINEAR);
        info.windowTexture->setWrapMode(GL_CLAMP_TO_EDGE);
        info.windowFramebuffer = std::make_unique<GLFramebuffer>(info.windowTexture.get());
        if (!info.windowFramebuffer->valid()) {
            info.windowFramebuffer.reset();
            info.windowTexture.reset();
            return false;
        }
        info.windowChanged = true;
        // none of it may go on a hardware plane of its own, past this
        info.windowEffect = ItemEffect(w->windowItem());
    }
    if (info.windowChanged || info.windowOpacity != w->opacity() || info.windowCrossFade != crossFade) {
        info.windowChanged = false;
        info.windowOpacity = w->opacity();
        info.windowCrossFade = crossFade;
        RenderTarget offscreenTarget(info.windowFramebuffer.get());
        RenderViewport offscreenViewport(window, scale, offscreenTarget, QPoint());
        GLFramebuffer::pushFramebuffer(info.windowFramebuffer.get());
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        WindowPaintData plain;
        // while KWin maximizes or tiles it, an effect after this one lays the
        // old picture over the new; left at 0 it would draw the old one alone
        plain.setCrossFadeProgress(crossFade);
        effects->drawWindow(offscreenTarget, offscreenViewport, w, PAINT_WINDOW_TRANSFORMED | PAINT_WINDOW_TRANSLUCENT, Region::infinite(), plain);
        GLFramebuffer::popFramebuffer();
    }
    return true;
}

// The window, from its texture onto glass in its own outline (shaders/window.frag); false: it couldn't be
bool LiquidGlassEffect::drawShaped(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, WindowPaintData &data, const LiquidGlassPlan &drawn)
{
    const double scale = viewport.scale();
    BlurEffectData &info = *drawn.data;
    const RectF window = snapToPixels(w->expandedGeometry(), scale);
    if (!takeWindow(w, info, window, scale, data.crossFadeProgress())) {
        return false;
    }
    const QSize size = info.windowTexture->size();
    const RectF placed = window.translated(data.xTranslation(), data.yTranslation());
    const Rect deviceBackground = viewport.mapToDeviceCoordinates(drawn.area).rounded();
    const Rect windowRect = viewport.mapToDeviceCoordinates(placed).rounded();
    const Rect deviceRect = info.bubble.splits && info.bubble.way != LiquidGlassBubble::Still ? windowRect.united(deviceBackground) : windowRect;
    const std::optional<int> vertexCount = uploadRects(deviceRegion, deviceRect, deviceBackground.topLeft());
    if (!vertexCount) {
        return false;
    }
    if (*vertexCount == 0) {
        return true;
    }
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    GLShader *shader = m_windowPass.shader();
    ShaderManager::instance()->pushShader(shader);
    QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
    projectionMatrix.translate(drawn.background.x(), drawn.background.y());
    const QPointF corner = windowRect.topLeft() - deviceBackground.topLeft();
    m_windowPass.set("modelViewProjectionMatrix", projectionMatrix);
    m_windowPass.set(drawn.outline, drawn.outline.nexts);
    const LiquidGlassBubble &bubble = info.bubble;
    const QSizeF open = bubble.open(m_frameTime);
    const double opened = std::min(open.width(), open.height());
    m_windowPass.set("frame", drawn.frameBox);
    m_windowPass.set("frameRadius", drawn.frameCorners);
    m_windowPass.set("bubble", QVector4D(bubble.way == LiquidGlassBubble::Still ? 0 : bubble.splits ? 2 : 1, bubble.shows(m_frameTime),
                                                              s_bubbleContent + (1 - s_bubbleContent) * opened, opened));
    m_windowPass.set("middle", QVector2D(drawn.middle - drawn.frame.center()) * scale);
    m_windowPass.set("settled", float(bubble.settled(m_frameTime)));
    m_windowPass.set("joined", int(drawn.outline.joined));
    m_windowPass.set("windowUnit", 0);
    m_windowPass.set("windowMatrix", info.windowTexture->matrix(NormalizedCoordinates));
    m_windowPass.set("area", QVector4D(corner.x(), corner.y(), size.width(), size.height()));
    m_windowPass.set("hairline", float(s_hairline * scale));
    // (a docked panel has no line and no glow, only what splits off it does; a list may scroll out of a popup, not
    // out of a panel)
    const GlassSettings::Frame &style = *drawn.style;
    m_windowPass.set("lines", QVector4D(drawn.docked ? 0 : style.hairline, scale, drawn.docked ? 0 : style.glow, style.glowDepth * scale));
    m_windowPass.set("shade", QVector2D(w->expandedGeometry() == w->frameGeometry() ? 0 : style.shadow, style.shadowSize * scale));
    m_windowPass.set("keep", float(w->isDock() ? 1 : s_edgeContent));
    m_windowPass.set("opacity", float(data.opacity()));
    m_windowPass.set("brightness", float(data.brightness()));
    shader->setColorspaceUniforms(ColorDescription::sRGB, renderTarget.colorDescription(), RenderingIntent::Perceptual);
    info.windowTexture->bind();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->bindArrays();
    vbo->draw(GL_TRIANGLES, 0, *vertexCount);
    vbo->unbindArrays();
    glDisable(GL_BLEND);
    info.windowTexture->unbind();
    ShaderManager::instance()->popShader();
    return true;
}

// A whole window as a sheet of glass (shaders/sheet.frag); false: it couldn't be
bool LiquidGlassEffect::drawSheet(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, WindowPaintData &data, const LiquidGlassPlan &drawn)
{
    static constexpr const char *names[] = {"papers[0]", "papers[1]", "papers[2]", "papers[3]", "papers[4]", "papers[5]", "papers[6]", "papers[7]",
                                              "papers[8]", "papers[9]", "papers[10]", "papers[11]", "papers[12]", "papers[13]", "papers[14]", "papers[15]",
                                              "papers[16]", "papers[17]", "papers[18]", "papers[19]"};
    static_assert(std::size(names) == GlassSettings::s_mostPapers);
    const double scale = viewport.scale();
    BlurEffectData &info = *drawn.data;
    const RectF window = snapToPixels(w->expandedGeometry(), scale);
    if (!takeWindow(w, info, window, scale, data.crossFadeProgress())) {
        return false;
    }
    // where that goes: KWin scales it about its frame's top left, and moves it
    const QPointF pivot = w->pos(), moved(data.xTranslation(), data.yTranslation());
    const RectF placed(pivot + moved + QPointF((window.x() - pivot.x()) * data.xScale(), (window.y() - pivot.y()) * data.yScale()),
                       QSizeF(window.width() * data.xScale(), window.height() * data.yScale()));
    const RectF deviceWindow = viewport.mapToDeviceCoordinates(placed);
    const Rect deviceBackground = viewport.mapToDeviceCoordinates(drawn.area).rounded();
    const std::optional<int> vertexCount = uploadRects(deviceRegion, deviceWindow.roundedOut(), deviceBackground.topLeft());
    if (!vertexCount) {
        return false;
    }
    if (*vertexCount == 0) {
        return true;
    }
    const bool zoomed = data.xScale() != 1 || data.yScale() != 1;
    const QPointF corner = (zoomed ? deviceWindow.topLeft() : QPointF(deviceWindow.rounded().topLeft())) - deviceBackground.topLeft();
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    GLShader *shader = m_sheetPass.shader();
    ShaderManager::instance()->pushShader(shader);
    QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
    projectionMatrix.translate(drawn.background.x(), drawn.background.y());
    m_sheetPass.set("modelViewProjectionMatrix", projectionMatrix);
    m_sheetPass.set(drawn.outline, 0);
    m_sheetPass.set("windowUnit", 0);
    m_sheetPass.set("windowMatrix", info.windowTexture->matrix(NormalizedCoordinates));
    m_sheetPass.set("area", QVector4D(corner.x(), corner.y(), info.windowTexture->width(), info.windowTexture->height()));
    m_sheetPass.set("zoom", QVector2D(data.xScale(), data.yScale()));
    for (int i = 0; i < m_settings.papers.size(); ++i) {
        m_sheetPass.set(names[i], m_settings.papers[i]);
    }
    m_sheetPass.set("paperCount", int(m_settings.papers.size()));
    m_sheetPass.set("tint", float(m_settings.sheets.tint));
    const GlassSettings::Frame &style = *drawn.style;
    m_sheetPass.set("lines", QVector4D(style.hairline, scale, style.glow, style.glowDepth * scale));
    // (in the room the window's own shadow has: a menu's is small)
    const QRectF outer = w->expandedGeometry(), inner = w->frameGeometry();
    const double room = std::min({inner.left() - outer.left(), inner.top() - outer.top(), outer.right() - inner.right(), outer.bottom() - inner.bottom()});
    m_sheetPass.set("shade", QVector2D(room > 1 ? style.shadow : 0, std::clamp(room, 1.0, style.shadowSize) * scale));
    m_sheetPass.set("opacity", float(data.opacity()));
    m_sheetPass.set("brightness", float(data.brightness()));
    shader->setColorspaceUniforms(ColorDescription::sRGB, renderTarget.colorDescription(), RenderingIntent::Perceptual);
    info.windowTexture->bind();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->bindArrays();
    vbo->draw(GL_TRIANGLES, 0, *vertexCount);
    vbo->unbindArrays();
    glDisable(GL_BLEND);
    info.windowTexture->unbind();
    ShaderManager::instance()->popShader();
    return true;
}

// The light on a window's rim has moved: it's drawn again. Of a sheet, that's big and there to stay, only the rim
void LiquidGlassEffect::relight(EffectWindow *w, const BlurEffectData &data)
{
    const QSizeF size = w->frameGeometry().size();
    const double in = 5 * s_rimBand + 1;
    if (!data.sheet || std::min(size.width(), size.height()) < 4 * in) {
        w->addRepaintFull();
        return;
    }
    w->addRepaint(RectF(0, 0, size.width(), in));
    w->addRepaint(RectF(0, size.height() - in, size.width(), in));
    w->addRepaint(RectF(0, in, in, size.height() - 2 * in));
    w->addRepaint(RectF(size.width() - in, in, in, size.height() - 2 * in));
}

void LiquidGlassEffect::drawRim(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, const LiquidGlassPlan &drawn)
{
    const double scale = viewport.scale();
    const RectF &glass = drawn.glass;

    // the light: the pointer, or a point off the glass's edge on the side it comes from, as far out as the
    // glass is thick, so it fades along the edges leading away from there
    QPointF light;
    double height, fade, opposite = m_settings.rim.opposite;
    if (m_settings.rim.followPointer) {
        light = QPointF(m_lightX.x, m_lightY.x);
        height = s_lightHeight;
        fade = 320;
        // over the glass, every edge faces away from it: they're lit from within
        const double in = std::min({light.x() - glass.left(), glass.right() - light.x(), light.y() - glass.top(), glass.bottom() - light.y()});
        opposite += (1 - opposite) * smoothStep(0, 40, in);
        if (rimChanges(glass, light, QPointF(m_lightX.target, m_lightY.target))) {
            relight(w, *drawn.data); // it isn't there yet
        }
        drawn.data->litFrom = light;
    } else {
        const double angle = m_settings.rim.angle * M_PI / 180;
        const double out = std::clamp(std::min(glass.width(), glass.height()), 40.0, 160.0);
        const QPointF centre = glass.center();
        // from the middle to the outline's box that way, and `out` past it
        const double sx = std::sin(angle), sy = -std::cos(angle);
        light = QPointF(centre.x() + std::clamp(sx * M_SQRT2, -1.0, 1.0) * glass.width() / 2 + sx * out,
                        centre.y() + std::clamp(sy * M_SQRT2, -1.0, 1.0) * glass.height() / 2 + sy * out);
        height = 0;
        fade = std::clamp(0.75 * std::max(glass.width(), glass.height()), 160.0, 700.0);
        drawn.data->litFrom.reset();
    }
    const double dx = std::max({glass.left() - light.x(), light.x() - glass.right(), 0.0});
    const double dy = std::max({glass.top() - light.y(), light.y() - glass.bottom(), 0.0});

    // what of the glass is being painted
    const Rect deviceRect = viewport.mapToDeviceCoordinates(drawn.area).rounded();
    // (its light reaches s_rimBand * 5 in from the outline, and that s_skinMost * 1.5 in from the frame)
    const int in = std::ceil(5 * s_rimBand + 1.5 * s_skinMost) + 1;
    const RectF middle = glass.adjusted(in, in, -in, -in);
    const Rect hole = middle.width() > 0 && middle.height() > 0 ? viewport.mapToDeviceCoordinates(middle).rounded() : Rect();
    const std::optional<int> vertexCount = uploadRects(deviceRegion, deviceRect, deviceRect.topLeft(), hole);
    if (!vertexCount || *vertexCount == 0) {
        return;
    }
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    GLShader *shader = m_rimPass.shader();
    ShaderManager::instance()->pushShader(shader);
    QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
    projectionMatrix.translate(drawn.background.x(), drawn.background.y());
    const bool waves = drawn.waves.x() > 0 && drawn.data->pool.wavesTexture;
    m_rimPass.set("modelViewProjectionMatrix", projectionMatrix);
    m_rimPass.set("size", QVector2D(drawn.background.width(), drawn.background.height()));
    m_rimPass.set(drawn.outline, drawn.outline.joined ? drawn.outline.nexts : 0);
    m_rimPass.set("opacity", drawn.opacity);
    m_rimPass.set("rim", QVector4D(m_settings.rim.width * scale, s_rimBand * scale, s_rimLine * m_settings.rim.strength, s_rimGlow * m_settings.rim.strength));
    m_rimPass.set("light", QVector4D((light.x() - drawn.area.x()) * scale, (light.y() - drawn.area.y()) * scale, height * scale, std::hypot(dx, dy) * scale));
    m_rimPass.set("fall", QVector4D(fade * scale, opposite, 1.4, (m_settings.rim.followPointer ? s_lightNear : 1.0) * scale));
    // the liquid's edge wanders `shore` px in from the rim and as far again
    const double inset = std::min(2 * m_settings.liquid.shore + 6, 0.35 * std::min(glass.width(), glass.height()));
    m_rimPass.set("waves", waves ? QVector3D(drawn.waves.x(), drawn.waves.y(), inset * scale) : QVector3D());
    m_rimPass.set("wavesUnit", 0);
    m_rimPass.set("frostUnit", 1);
    m_rimPass.set("behind", drawn.blurred ? QVector3D(s_rimTinge, s_rimBehind * scale, m_settings.innerLine) : QVector3D());
    shader->setColorspaceUniforms(ColorDescription::sRGB, renderTarget.colorDescription(), RenderingIntent::Perceptual);
    if (drawn.blurred) {
        glActiveTexture(GL_TEXTURE1);
        drawn.blurred->bind();
        glActiveTexture(GL_TEXTURE0);
    }
    if (waves) {
        drawn.data->pool.wavesTexture->bind();
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->bindArrays();
    vbo->draw(GL_TRIANGLES, 0, *vertexCount);
    vbo->unbindArrays();
    glDisable(GL_BLEND);
    if (drawn.blurred) {
        glActiveTexture(GL_TEXTURE1);
        drawn.blurred->unbind();
        glActiveTexture(GL_TEXTURE0);
    }
    if (waves) {
        drawn.data->pool.wavesTexture->unbind();
    }
    ShaderManager::instance()->popShader();
}

} // namespace KWin
