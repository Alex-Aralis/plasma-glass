/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2011 Philipp Knechtges <philipp-dev@knechtges.com>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// plasma-glass's Liquid Glass effect: KWin 6.7.5's blur effect (plugins/blur) with the glass drawn in it, built as a
// plugin of its own (tools/kwin-effect.sh) so it can be swapped into a running KWin. It replaces the built-in blur
// (kwinrc [Plugins] blurEnabled=false, liquidglassEnabled=true) and reads its settings ([Effect-blur]), so System
// Settings' blur strength still applies.
//
// This file is KWin's blur, kept close to it, with calls into the glass's own files:
//   glasssettings  which style is in use, and plasma-glassrc
//   glassmotion    the edges' springs, and the drop a popup comes as: geometry and time only
//   glassoutline   what shaders/outline.glsl takes, and the glass's shaders
//   glassliquid    the liquid, on the GPU
//   glasswindows   which windows are glass, where their glass is now, what it's joined to
//   glassdraw      drawing it: the bevel, the glass and what the window has on it, the light on the rim
//   glassinput     the pointer: clicks, and the light that follows it

#include "liquidglass.h"
#include "glasslogging.h"
// KConfigSkeleton
#include "liquidglassconfig.h"

#include "config-kwin.h"

#include <QCoreApplication>

#include "core/output.h"
#include "core/renderbackend.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "input.h"
#include "opengl/glplatform.h"
#include "scene/backgroundeffectitem.h"
#include "scene/scene.h"
#include "scene/windowitem.h"
#include "wayland/backgroundeffect_v1.h"
#include "wayland/display.h"
#include "wayland/surface.h"
#include "wayland_server.h"
#include "window.h"

#if KWIN_BUILD_X11
#include "utils/xcbutils.h"
#include "x11window.h"
#endif

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QGuiApplication>
#include <QMatrix4x4>
#include <QScreen>
#include <QTime>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <chrono>
#include <cmath> // for ceil()
#include <cstdlib>

#include <KDecoration3/Decoration>

Q_LOGGING_CATEGORY(KWIN_LIQUIDGLASS, "kwin_effect_liquidglass", QtWarningMsg)

namespace KWin
{

static const QByteArray s_blurAtomName = QByteArrayLiteral("_KDE_NET_WM_BLUR_BEHIND_REGION");

static QMatrix4x4 colorTransformMatrix(qreal saturation, qreal contrast)
{
    QMatrix4x4 saturationMatrix;
    QMatrix4x4 contrastMatrix;

    if (!qFuzzyCompare(saturation, 1.0)) {
        const qreal rval = (1.0 - saturation) * 0.2126;
        const qreal gval = (1.0 - saturation) * 0.7152;
        const qreal bval = (1.0 - saturation) * 0.0722;

        saturationMatrix = QMatrix4x4(rval + saturation, rval, rval, 0.0,
                                      gval, gval + saturation, gval, 0.0,
                                      bval, bval, bval + saturation, 0.0,
                                      0.0, 0.0, 0.0, 1.0);
    }

    if (!qFuzzyCompare(contrast, 1.0)) {
        const float transl = (1.0 - contrast) / 2.0;

        contrastMatrix = QMatrix4x4(contrast, 0.0, 0.0, 0.0,
                                    0.0, contrast, 0.0, 0.0,
                                    0.0, 0.0, contrast, 0.0,
                                    transl, transl, transl, 1.0);
    }

    return contrastMatrix * saturationMatrix;
}

LiquidGlassEffect::LiquidGlassEffect()
{
    LiquidGlassConfig::instance(effects->config());

    m_onscreenPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(PLASMA_GLASS_SHADERS "vertex.vert"),
                                                                              QStringLiteral(PLASMA_GLASS_SHADERS "onscreen.frag"));
    if (!m_onscreenPass.shader) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load onscreen pass shader";
        return;
    } else {
        m_onscreenPass.mvpMatrixLocation = m_onscreenPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_onscreenPass.colorMatrixLocation = m_onscreenPass.shader->uniformLocation("colorMatrix");
        m_onscreenPass.offsetLocation = m_onscreenPass.shader->uniformLocation("offset");
        m_onscreenPass.halfpixelLocation = m_onscreenPass.shader->uniformLocation("halfpixel");
    }

    m_roundedOnscreenPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                     QStringLiteral(PLASMA_GLASS_SHADERS "onscreen_rounded.vert"),
                                                                                     QStringLiteral(PLASMA_GLASS_SHADERS "onscreen_rounded.frag"));
    if (!m_roundedOnscreenPass.shader) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load onscreen pass shader";
        return;
    } else {
        m_roundedOnscreenPass.mvpMatrixLocation = m_roundedOnscreenPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_roundedOnscreenPass.colorMatrixLocation = m_roundedOnscreenPass.shader->uniformLocation("colorMatrix");
        m_roundedOnscreenPass.offsetLocation = m_roundedOnscreenPass.shader->uniformLocation("offset");
        m_roundedOnscreenPass.halfpixelLocation = m_roundedOnscreenPass.shader->uniformLocation("halfpixel");
        m_roundedOnscreenPass.boxLocation = m_roundedOnscreenPass.shader->uniformLocation("box");
        m_roundedOnscreenPass.cornerRadiusLocation = m_roundedOnscreenPass.shader->uniformLocation("cornerRadius");
        m_roundedOnscreenPass.opacityLocation = m_roundedOnscreenPass.shader->uniformLocation("opacity");
    }

    // plasma-glass: without the first, Liquid Glass is blurred as any other surface is; without the second, it keeps
    // the shape the style draws it in; and without the third its rim has only the style's own hairline
    const QString rounded = QStringLiteral("onscreen_rounded.vert");
    if (!m_bevelPass.load(rounded, QStringLiteral("onscreen_bevel.frag")) || !m_windowPass.load(rounded, QStringLiteral("window.frag"))
        || !m_rimPass.load(rounded, QStringLiteral("rim.frag")) || !m_sheetPass.load(rounded, QStringLiteral("sheet.frag"))) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load a Liquid Glass shader";
    }
    connect(&m_settings, &GlassSettings::changed, this, [this]() {
        // (which windows are glass may have changed too)
        const auto windows = effects->stackingOrder();
        for (EffectWindow *w : windows) {
            const auto it = m_windows.find(w);
            if ((it != m_windows.end() && it->second.sheet) != isSheet(w)) {
                updateBlurRegion(w);
            }
        }
        effects->addRepaintFull();
    });

    m_downsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                QStringLiteral(PLASMA_GLASS_SHADERS "vertex.vert"),
                                                                                QStringLiteral(PLASMA_GLASS_SHADERS "downsample.frag"));
    if (!m_downsamplePass.shader) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load downsampling pass shader";
        return;
    } else {
        m_downsamplePass.mvpMatrixLocation = m_downsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_downsamplePass.offsetLocation = m_downsamplePass.shader->uniformLocation("offset");
        m_downsamplePass.halfpixelLocation = m_downsamplePass.shader->uniformLocation("halfpixel");
        m_downsamplePass.withinLocation = m_downsamplePass.shader->uniformLocation("within");
        m_downsamplePass.beyondLocation = m_downsamplePass.shader->uniformLocation("beyond");
    }

    m_upsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(PLASMA_GLASS_SHADERS "vertex.vert"),
                                                                              QStringLiteral(PLASMA_GLASS_SHADERS "upsample.frag"));
    if (!m_upsamplePass.shader) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load upsampling pass shader";
        return;
    } else {
        m_upsamplePass.mvpMatrixLocation = m_upsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_upsamplePass.offsetLocation = m_upsamplePass.shader->uniformLocation("offset");
        m_upsamplePass.halfpixelLocation = m_upsamplePass.shader->uniformLocation("halfpixel");
    }

    m_noisePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                           QStringLiteral(PLASMA_GLASS_SHADERS "vertex.vert"),
                                                                           QStringLiteral(PLASMA_GLASS_SHADERS "noise.frag"));
    if (!m_noisePass.shader) {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to load noise pass shader";
        return;
    } else {
        m_noisePass.mvpMatrixLocation = m_noisePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_noisePass.noiseTextureSizeLocation = m_noisePass.shader->uniformLocation("noiseTextureSize");
    }

    initBlurStrengthValues();
    reconfigure(ReconfigureAll);

#if KWIN_BUILD_X11
    if (effects->xcbConnection()) {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    }
#endif

    waylandServer()->backgroundEffectManager()->addBlurCapability();

    connect(effects, &EffectsHandler::windowAdded, this, &LiquidGlassEffect::slotWindowAdded);
    connect(effects, &EffectsHandler::windowAdded, this, [this](EffectWindow *w) {
        m_added[w] = glassNow();
    });
    connect(effects, &EffectsHandler::windowClosed, this, &LiquidGlassEffect::slotWindowClosed);
    connect(effects, &EffectsHandler::windowDeleted, this, &LiquidGlassEffect::slotWindowDeleted);
    input()->installInputEventSpy(this);
    connect(effects, &EffectsHandler::viewRemoved, this, &LiquidGlassEffect::slotViewRemoved);
#if KWIN_BUILD_X11
    connect(effects, &EffectsHandler::propertyNotify, this, &LiquidGlassEffect::slotPropertyNotify);
    connect(effects, &EffectsHandler::xcbConnectionChanged, this, [this]() {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    });
#endif

    // Fetch the blur regions for all windows
    const auto stackingOrder = effects->stackingOrder();
    for (EffectWindow *window : stackingOrder) {
        slotWindowAdded(window);
    }

    QDBusConnection::sessionBus().registerObject(QStringLiteral("/org/kde/KWin/LiquidGlass"), QStringLiteral("org.kde.KWin.LiquidGlass"),
                                                 this, QDBusConnection::ExportScriptableSlots);
    // Plasma says what its volume popup shows (and brightness, ...)
    QDBusConnection::sessionBus().connect(QString(), QStringLiteral("/org/kde/osdService"), QStringLiteral("org.kde.osdService"), QStringLiteral("osdProgress"),
                                          this, SLOT(slotLevelShown(QString, int, int)));

    m_valid = true;
}

LiquidGlassEffect::~LiquidGlassEffect()
{
    // the closed windows still sinking go now, while what they leave here is still there to be cleared away
    std::exchange(m_sinking, {}).clear();
    if (m_valid) {
        QDBusConnection::sessionBus().unregisterObject(QStringLiteral("/org/kde/KWin/LiquidGlass"));
    }
    waylandServer()->backgroundEffectManager()->removeBlurCapability();
}

QString LiquidGlassEffect::Build() const
{
    return QStringLiteral(PLASMA_GLASS_BUILD_ID);
}

void LiquidGlassEffect::Advance(double milliseconds)
{
    if (glassClockStepped()) {
        advanceGlassClock(milliseconds / 1000);
        effects->addRepaintFull();
    }
}

void LiquidGlassEffect::Stir(bool busy, int side, double at)
{
    if (!calledFromDBus()) {
        return;
    }
    const QDBusReply<uint> pid = connection().interface()->servicePid(message().service());
    if (!pid.isValid()) {
        return;
    }
    // kept by process, for the windows it shows later too (KRunner's is a new one each time it opens)
    LiquidGlassClient &client = m_liquidGlassClients[pid_t(pid.value())];
    client.busy = busy;
    client.side = std::clamp(side, 0, 3);
    client.at = at;
    for (auto &[window, data] : m_windows) {
        if (window->pid() == pid_t(pid.value())) {
            window->addRepaintFull();
        }
    }
}

void LiquidGlassEffect::initBlurStrengthValues()
{
    // This function creates an array of blur strength values that are evenly distributed

    // The range of the slider on the blur settings UI
    int numOfBlurSteps = 15;
    int remainingSteps = numOfBlurSteps;

    /*
     * Explanation for these numbers:
     *
     * The texture blur amount depends on the downsampling iterations and the offset value.
     * By changing the offset we can alter the blur amount without relying on further downsampling.
     * But there is a minimum and maximum value of offset per downsample iteration before we
     * get artifacts.
     *
     * The minOffset variable is the minimum offset value for an iteration before we
     * get blocky artifacts because of the downsampling.
     *
     * The maxOffset value is the maximum offset value for an iteration before we
     * get diagonal line artifacts because of the nature of the dual kawase blur algorithm.
     *
     * The expandSize value is the minimum value for an iteration before we reach the end
     * of a texture in the shader and sample outside of the area that was copied into the
     * texture from the screen.
     */

    // {minOffset, maxOffset, expandSize}
    blurOffsets.append({1.0, 2.0, 10}); // Down sample size / 2
    blurOffsets.append({2.0, 3.0, 20}); // Down sample size / 4
    blurOffsets.append({2.0, 5.0, 50}); // Down sample size / 8
    blurOffsets.append({3.0, 8.0, 150}); // Down sample size / 16
    // blurOffsets.append({5.0, 10.0, 400}); // Down sample size / 32
    // blurOffsets.append({7.0, ?.0});       // Down sample size / 64

    float offsetSum = 0;

    for (int i = 0; i < blurOffsets.size(); i++) {
        offsetSum += blurOffsets[i].maxOffset - blurOffsets[i].minOffset;
    }

    for (int i = 0; i < blurOffsets.size(); i++) {
        int iterationNumber = std::ceil((blurOffsets[i].maxOffset - blurOffsets[i].minOffset) / offsetSum * numOfBlurSteps);
        remainingSteps -= iterationNumber;

        if (remainingSteps < 0) {
            iterationNumber += remainingSteps;
        }

        float offsetDifference = blurOffsets[i].maxOffset - blurOffsets[i].minOffset;

        for (int j = 1; j <= iterationNumber; j++) {
            // {iteration, offset}
            blurStrengthValues.append({i + 1, blurOffsets[i].minOffset + (offsetDifference / iterationNumber) * j});
        }
    }
}

void LiquidGlassEffect::reconfigure(ReconfigureFlags flags)
{
    LiquidGlassConfig::self()->read();

    int blurStrength = LiquidGlassConfig::blurStrength() - 1;
    m_iterationCount = blurStrengthValues[blurStrength].iteration;
    m_offset = blurStrengthValues[blurStrength].offset;
    m_expandSize = blurOffsets[m_iterationCount - 1].expandSize;
    m_noiseStrength = LiquidGlassConfig::noiseStrength();
    m_colorMatrix = colorTransformMatrix(LiquidGlassConfig::saturation() / 100.0, 1.0);
    for (auto &[window, data] : m_windows) {
        data.blurItem->setPixelsToExpandRepaintsBelowOpaqueRegions(m_expandSize);
    }

    // Update all windows for the blur to take effect
    effects->addRepaintFull();
}

void LiquidGlassEffect::updateBlurRegion(EffectWindow *w)
{
    // plasma-glass: a window on its way out keeps the shape it had. Its surface may be another's by now: KRunner's,
    // opened again at once, comes up with the same one, as small as it starts
    if (w->isDeleted()) {
        return;
    }

    std::optional<RegionF> content;
    std::optional<RegionF> frame;

#if KWIN_BUILD_X11
    if (net_wm_blur_region != XCB_ATOM_NONE) {
        if (const auto x11Window = qobject_cast<X11Window *>(w->window())) {
            Xcb::Property wmBlurRegionProperty(false, x11Window->window(), net_wm_blur_region, XCB_ATOM_CARDINAL, 0, 32768);
            if (const auto cardinals = wmBlurRegionProperty.array<uint32_t>()) {
                if (cardinals->size() == 0 || cardinals->size() == 1) {
                    // It means blur background behind whole window.
                    content = RegionF();
                } else if (cardinals->size() % 4 == 0) {
                    RegionF region;
                    for (uint i = 0; i < cardinals->size();) {
                        const int x = (*cardinals)[i++];
                        const int y = (*cardinals)[i++];
                        const int w = (*cardinals)[i++];
                        const int h = (*cardinals)[i++];
                        region += Xcb::fromXNative(Rect(x, y, w, h));
                    }
                    content = region;
                }
            }
        }
    }
#endif

    if (SurfaceInterface *surface = w->surface()) {
        if (!surface->blurRegion().isEmpty()) {
            content = surface->blurRegion();
        }
    }

    if (auto internal = w->internalWindow()) {
        const auto property = internal->property("kwin_blur");
        if (property.isValid()) {
            content = property.value<RegionF>();
        }
    }

    if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
        frame = decorationBlurRegion(w);
    }

    const bool sheet = !content && isSheet(w);
    if (content.has_value() || frame.has_value() || sheet) {
        BlurEffectData &data = m_windows[w];
        data.sheet = sheet;
        data.content = content;
        data.frame = frame;
        if (!data.blurItem) {
            data.blurItem = std::make_unique<BackgroundEffectItem>(w->windowItem());
        }
        data.blurItem->setPixelsToExpandRepaintsBelowOpaqueRegions(m_expandSize);
        // (a sheet's is all of the window, however big that gets: KWin cuts this to it)
        data.blurItem->setEffectBoundingRect(sheet ? RectF(0, 0, 1 << 20, 1 << 20) : blurRegion(w).boundingRect());
    } else {
        if (auto it = m_windows.find(w); it != m_windows.end()) {
            effects->makeOpenGLContextCurrent();
            m_windows.erase(it);
        }
    }
}

void LiquidGlassEffect::slotWindowAdded(EffectWindow *w)
{
    SurfaceInterface *surf = w->surface();

    if (surf) {
        windowBlurChangedConnections[w] = connect(surf, &SurfaceInterface::blurChanged, this, [this, w]() {
            if (w) {
                updateBlurRegion(w);
            }
        });
    }
    if (auto internal = w->internalWindow()) {
        internal->installEventFilter(this);
    }

    connect(w, &EffectWindow::windowDamaged, this, [this](EffectWindow *w) {
        if (const auto it = m_windows.find(w); it != m_windows.end()) {
            it->second.windowChanged = true;
        }
    });

    setupDecorationConnections(w);
    connect(w, &EffectWindow::windowDecorationChanged, this, [this, w]() {
        setupDecorationConnections(w);
        updateBlurRegion(w);
    });
    connect(w->window(), &Window::windowClassChanged, this, [this, w]() {
        updateBlurRegion(w);
    });

    updateBlurRegion(w);
    if (w->isOnScreenDisplay()) {
        connect(w, &EffectWindow::windowFrameGeometryChanged, this, [this, w]() { // (KWin puts it back as its size changes)
            seatOsd(w);
        });
        seatOsd(w);
    }
}

void LiquidGlassEffect::slotWindowDeleted(EffectWindow *w)
{
    m_added.erase(w);
    for (auto &[other, data] : m_windows) {
        if (data.bubble.source == w) {
            data.bubble.source = nullptr;
        }
    }
    if (w == m_clickWindow) {
        m_clickWindow = nullptr;
    }
    if (auto it = m_windows.find(w); it != m_windows.end() && &it->second.pool == m_liquid.logged) {
        m_liquid.logged = nullptr;
    }
    if (auto it = m_windows.find(w); it != m_windows.end()) {
        effects->makeOpenGLContextCurrent();
        m_windows.erase(it);
    }
    if (auto it = windowBlurChangedConnections.find(w); it != windowBlurChangedConnections.end()) {
        disconnect(*it);
        windowBlurChangedConnections.erase(it);
    }
}

void LiquidGlassEffect::slotViewRemoved(KWin::RenderView *view)
{
    for (auto &[window, data] : m_windows) {
        if (auto it = data.render.find(view); it != data.render.end()) {
            effects->makeOpenGLContextCurrent();
            data.render.erase(it);
        }
    }
}

#if KWIN_BUILD_X11
void LiquidGlassEffect::slotPropertyNotify(EffectWindow *w, long atom)
{
    if (w && atom == net_wm_blur_region && net_wm_blur_region != XCB_ATOM_NONE) {
        updateBlurRegion(w);
    }
}
#endif

void LiquidGlassEffect::setupDecorationConnections(EffectWindow *w)
{
    if (!w->decoration()) {
        return;
    }

    connect(w->decoration(), &KDecoration3::Decoration::blurRegionChanged, this, [this, w]() {
        updateBlurRegion(w);
    });
}

bool LiquidGlassEffect::eventFilter(QObject *watched, QEvent *event)
{
    auto internal = qobject_cast<QWindow *>(watched);
    if (internal && event->type() == QEvent::DynamicPropertyChange) {
        QDynamicPropertyChangeEvent *pe = static_cast<QDynamicPropertyChangeEvent *>(event);
        if (pe->propertyName() == "kwin_blur") {
            if (auto w = effects->findWindow(internal)) {
                updateBlurRegion(w);
            }
        }
    }
    return false;
}

bool LiquidGlassEffect::enabledByDefault()
{
    const auto context = effects->openglContext();
    if (!context || context->isSoftwareRenderer()) {
        return false;
    }
    GLPlatform *gl = context->glPlatform();

    if (gl->isIntel() && gl->chipClass() < SandyBridge) {
        return false;
    }
    if (gl->isPanfrost() && gl->chipClass() <= MaliT8XX) {
        return false;
    }
    // The blur effect works, but is painfully slow (FPS < 5) on Mali and VideoCore
    if (gl->isLima() || gl->isVideoCore4() || gl->isVideoCore3D()) {
        return false;
    }
    return true;
}

bool LiquidGlassEffect::supported()
{
    // only in the KWin it was built against: another one's classes may be laid out differently
    // (tools/kwin-effect.sh rebuilds it after every KWin update)
    return effects->isOpenGLCompositing() && QCoreApplication::applicationVersion() == KWIN_VERSION_STRING;
}

bool LiquidGlassEffect::decorationSupportsBlurBehind(const EffectWindow *w) const
{
    return w->decoration() && !w->decoration()->blurRegion().isNull();
}

RegionF LiquidGlassEffect::decorationBlurRegion(const EffectWindow *w) const
{
    if (!decorationSupportsBlurBehind(w)) {
        return RegionF();
    }

    RegionF decorationRegion = RegionF(w->decoration()->rect()) - w->contentsRect();
    //! we return only blurred regions that belong to decoration region
    return decorationRegion.intersected(RegionF(w->decoration()->blurRegion()));
}

RegionF LiquidGlassEffect::blurRegion(EffectWindow *w) const
{
    RegionF region;

    if (auto it = m_windows.find(w); it != m_windows.end()) {
        if (it->second.sheet) {
            return RegionF(RectF(QPointF(0, 0), w->frameGeometry().size()));
        }
        const std::optional<RegionF> &content = it->second.content;
        const std::optional<RegionF> &frame = it->second.frame;
        if (content.has_value()) {
            if (content->isEmpty()) {
                // An empty region means that the blur effect should be enabled
                // for the whole window.
                region = w->contentsRect();
            } else {
                region = content->translated(w->contentsRect().topLeft()) & w->contentsRect();
            }
            if (frame.has_value()) {
                region += frame.value();
            }
        } else if (frame.has_value()) {
            region = frame.value();
        }
    }

    return region;
}

void LiquidGlassEffect::prePaintScreen(ScreenPrePaintData &data)
{
    m_currentView = data.view;
    // plasma-glass: the liquid runs up to when this frame shows, in steps as even as the screen's refreshes
    m_frameTime = data.frame && !glassClockStepped() ? std::chrono::duration<double>(data.frame->targetPageflipTime().time_since_epoch()).count() : glassNow();

    stepLight();
    for (auto &[w, info] : m_windows) {
        if (info.bubble.way != LiquidGlassBubble::Still) {
            const RectF frame = frameOf(w, info);
            info.bubble.follow(frame, m_frameTime);
            if (info.bubble.splits) {
                // all it may cover is painted, for the size it has now: what postPaintScreen() asked for was for the
                // one it had, and it's cut off at its frame if any of that is missing
                data.paint |= Region(info.bubble.reach(frame).roundedOut());
            }
        }
    }

    effects->prePaintScreen(data);
}

void LiquidGlassEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data)
{
    const auto it = m_windows.find(w);
    if (it != m_windows.end() && it->second.bubble.way != LiquidGlassBubble::Still) {
        // or a closed window that has given up its contents wouldn't be painted at all: there's nothing to it now
        // (what it looked like is in windowTexture)
        data.setTransformed();
    } else if (it != m_windows.end() && it->second.sheet) {
        data.setTranslucent(); // it says it's opaque: KWin would leave out what's behind it
    }
    effects->prePaintWindow(view, w, data);
}

bool LiquidGlassEffect::shouldBlur(const RenderViewport &viewport, const EffectWindow *w, int mask, const WindowPaintData &data) const
{
    if (effects->activeFullScreenEffect() && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    if (w->isDesktop()) {
        return false;
    }

    if (const auto it = m_windows.find(const_cast<EffectWindow *>(w)); it != m_windows.end() && it->second.bubble.way != LiquidGlassBubble::Still) {
        return true;
    }

    if (const auto it = m_windows.find(const_cast<EffectWindow *>(w)); it != m_windows.end() && it->second.sheet) {
        // it stays glass while KWin scales and moves it (or it would turn opaque as it opens and closes), but not where
        // another effect takes a picture of it, to bend that: there's nothing behind it there
        return data.rotationAngle() == 0 && m_currentView && viewport.renderRect() == m_currentView->viewport();
    }

    bool scaled = !qFuzzyCompare(data.xScale(), 1.0) && !qFuzzyCompare(data.yScale(), 1.0);
    bool translated = data.xTranslation() || data.yTranslation();

    if ((scaled || (translated || (mask & PAINT_WINDOW_TRANSFORMED))) && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    return true;
}

void LiquidGlassEffect::drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &region, WindowPaintData &data)
{
    if (const auto it = m_windows.find(w); it != m_windows.end()) {
        LiquidGlassBubble &bubble = it->second.bubble;
        if (const auto added = m_added.find(w); added != m_added.end()) {
            if (glassNow() - added->second < 1) {
                riseAsBubble(w, it->second);
            }
            m_added.erase(added);
        }
        if (bubble.gone) {
            return;
        }
        if (bubble.way != LiquidGlassBubble::Still) {
            // where KWin is sliding it from doesn't matter, only where it's making room for other popups
            data.setXScale(1);
            data.setYScale(1);
            data.setXTranslation(0);
            if (!bubble.sideways) {
                data.setYTranslation(0);
            }
            data.setOpacity(bubble.opacity(m_frameTime));
        }
    }
    // Splitting off, it draws outside its frame, over to what it splits off: KWin's sliding effects, which don't
    // know that they aren't sliding it, leave it only a part of what's being painted
    const auto it = m_windows.find(w);
    const bool splitting = it != m_windows.end() && it->second.bubble.splits && it->second.bubble.way != LiquidGlassBubble::Still;
    const Region deviceRegion = splitting && region != Region::infinite() ? m_painted : region;
    m_drawn.reset();
    blur(renderTarget, viewport, w, mask, deviceRegion, data);
    const std::optional<LiquidGlassPlan> drawn = std::exchange(m_drawn, std::nullopt);

    // Draw the window over the blurred area: on the effect's own glass if it's one of the style's, or as it is
    if (!drawn || !drawn->shaped
        || !(drawn->sheet ? drawSheet(renderTarget, viewport, w, deviceRegion, data, *drawn) : drawShaped(renderTarget, viewport, w, deviceRegion, data, *drawn))) {
        effects->drawWindow(renderTarget, viewport, w, mask, deviceRegion, data);
    }

    // and the light on its rim over that
    if (drawn && drawn->rim) {
        drawRim(renderTarget, viewport, w, deviceRegion, *drawn);
    }
}

GLTexture *LiquidGlassEffect::ensureNoiseTexture()
{
    if (m_noiseStrength == 0) {
        return nullptr;
    }

    const qreal scale = std::max(1.0, QGuiApplication::primaryScreen()->logicalDotsPerInch() / 96.0);
    if (!m_noisePass.noiseTexture || m_noisePass.noiseTextureScale != scale || m_noisePass.noiseTextureStength != m_noiseStrength) {
        // Init randomness based on time
        std::srand((uint)QTime::currentTime().msec());

        QImage noiseImage(QSize(256, 256), QImage::Format_Grayscale8);

        for (int y = 0; y < noiseImage.height(); y++) {
            uint8_t *noiseImageLine = (uint8_t *)noiseImage.scanLine(y);

            for (int x = 0; x < noiseImage.width(); x++) {
                noiseImageLine[x] = std::rand() % m_noiseStrength;
            }
        }

        noiseImage = noiseImage.scaled(noiseImage.size() * scale);

        m_noisePass.noiseTexture = GLTexture::upload(noiseImage);
        if (!m_noisePass.noiseTexture) {
            return nullptr;
        }
        m_noisePass.noiseTexture->setFilter(GL_NEAREST);
        m_noisePass.noiseTexture->setWrapMode(GL_REPEAT);
        m_noisePass.noiseTextureScale = scale;
        m_noisePass.noiseTextureStength = m_noiseStrength;
    }

    return m_noisePass.noiseTexture.get();
}

void LiquidGlassEffect::blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }

    BlurEffectData &blurInfo = it->second;
    BlurRenderData &renderInfo = blurInfo.render[m_currentView];
    if (!shouldBlur(viewport, w, mask, data)) {
        return;
    }

    // Compute the effective blur shape. Note that if the window is transformed, so will be the blur shape.
    RegionF blurShape = blurRegion(w);
    if (data.xScale() != 1 || data.yScale() != 1) {
        blurShape.scale(data.xScale(), data.yScale());
    }
    if (data.xTranslation() || data.yTranslation()) {
        blurShape.translate(data.xTranslation(), data.yTranslation());
    }

    blurShape.translate(w->pos());

    const auto opacity = w->opacity() * data.opacity();
    size_t iterationCount = m_iterationCount;
    float offset = m_offset;
    Rect frameRect = blurShape.boundingRect().rounded();
    Rect backgroundRect = frameRect;

    // plasma-glass: a Liquid Glass surface, which has a shape of its own, and is frosted more lightly than other blur
    m_drawn = planGlass(viewport, w, blurInfo, blurShape, deviceRegion, data);
    LiquidGlassPlan *const glass = m_drawn ? &*m_drawn : nullptr;
    if (glass) {
        const BlurValuesStruct &frost = blurStrengthValues[std::clamp(glass->frosted ? glass->frosted->frost : m_settings.frost, 1, LiquidGlassConfig::blurStrength()) - 1];
        iterationCount = frost.iteration;
        offset = frost.offset;
        backgroundRect = glass->area;
        if (glass->sheet) {
            frameRect = glass->within;
        }
    }

    const Rect scaledBackgroundRect = backgroundRect.scaled(viewport.scale()).rounded();
    const Rect deviceBackgroundRect = viewport.mapToDeviceCoordinates(backgroundRect).rounded();

    // Get the effective shape that will be actually blurred. It's possible that all of it will be clipped.
    QList<RectF> effectiveShape;
    effectiveShape.reserve(blurShape.rects().size());
    if (deviceRegion != Region::infinite()) {
        for (const Rect &clipRect : deviceRegion.rects()) {
            const RectF deviceClipRect = clipRect.translated(-deviceBackgroundRect.topLeft());
            for (const RectF &shapeRect : blurShape.rects()) {
                const RectF deviceShapeRect = shapeRect.translated(-backgroundRect.topLeft()).scaled(viewport.scale()).rounded();
                if (const RectF intersected = deviceClipRect.intersected(deviceShapeRect); !intersected.isEmpty()) {
                    effectiveShape.append(intersected);
                }
            }
        }
    } else {
        for (const RectF &rect : blurShape.rects()) {
            effectiveShape.append(rect.translated(-backgroundRect.topLeft()).scaled(viewport.scale()).rounded());
        }
    }
    // glass with a shape of its own is all of its background, as far as the shader finds it inside
    if (glass && glass->shaped) {
        const RectF whole(0, 0, scaledBackgroundRect.width(), scaledBackgroundRect.height());
        effectiveShape.clear();
        if (deviceRegion != Region::infinite()) {
            for (const Rect &clipRect : deviceRegion.rects()) {
                if (const RectF in = RectF(clipRect.translated(-deviceBackgroundRect.topLeft())).intersected(whole); !in.isEmpty()) {
                    effectiveShape.append(in);
                }
            }
        } else {
            effectiveShape.append(whole);
        }
    }
    if (effectiveShape.isEmpty()) {
        return;
    }

    // Maybe reallocate offscreen render targets. Keep in mind that the first one contains
    // original background behind the window, it's not blurred.
    GLenum textureFormat = GL_RGBA8;
    if (renderTarget.texture()) {
        textureFormat = renderTarget.texture()->internalFormat();
    }

    if (renderInfo.framebuffers.size() != (iterationCount + 1) || renderInfo.textures[0]->size() != backgroundRect.size() || renderInfo.textures[0]->internalFormat() != textureFormat) {
        renderInfo.framebuffers.clear();
        renderInfo.textures.clear();

        glClearColor(0, 0, 0, 0);
        for (size_t i = 0; i <= iterationCount; ++i) {
            auto texture = GLTexture::allocate(textureFormat, backgroundRect.size() / (1 << i));
            if (!texture) {
                qCWarning(KWIN_LIQUIDGLASS) << "Failed to allocate an offscreen texture";
                return;
            }
            texture->setFilter(GL_LINEAR);
            texture->setWrapMode(GL_CLAMP_TO_EDGE);

            auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
            if (!framebuffer->valid()) {
                qCWarning(KWIN_LIQUIDGLASS) << "Failed to create an offscreen framebuffer";
                return;
            }
            EglContext::currentContext()->pushFramebuffer(framebuffer.get());
            glClear(GL_COLOR_BUFFER_BIT);
            EglContext::currentContext()->popFramebuffer();
            renderInfo.textures.push_back(std::move(texture));
            renderInfo.framebuffers.push_back(std::move(framebuffer));
        }
    }

    // Fetch the pixels behind the shape that is going to be blurred.
    const Region dirtyRegion = viewport.mapFromDeviceCoordinatesContained(deviceRegion) & backgroundRect;
    for (const Rect &dirtyRect : dirtyRegion.rects()) {
        renderInfo.framebuffers[0]->blitFromRenderTarget(renderTarget, viewport, dirtyRect, dirtyRect.translated(-backgroundRect.topLeft()));
    }

    // Upload the geometry: the first 6 vertices are used when downsampling and upsampling offscreen,
    // the remaining vertices are used when rendering on the screen.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(std::span(GLVertexBuffer::GLVertex2DLayout), sizeof(GLVertex2D));

    const int vertexCount = effectiveShape.size() * 6;
    if (auto result = vbo->map<GLVertex2D>(6 + vertexCount)) {
        auto map = *result;

        size_t vboIndex = 0;

        // The geometry that will be blurred offscreen, in logical pixels.
        {
            const RectF localRect = RectF(0, 0, backgroundRect.width(), backgroundRect.height());

            const float x0 = localRect.left();
            const float y0 = localRect.top();
            const float x1 = localRect.right();
            const float y1 = localRect.bottom();

            const float u0 = x0 / backgroundRect.width();
            const float v0 = 1.0f - y0 / backgroundRect.height();
            const float u1 = x1 / backgroundRect.width();
            const float v1 = 1.0f - y1 / backgroundRect.height();

            // first triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        // The geometry that will be painted on screen, in device pixels.
        for (const RectF &rect : effectiveShape) {
            const float x0 = rect.left();
            const float y0 = rect.top();
            const float x1 = rect.right();
            const float y1 = rect.bottom();

            const float u0 = x0 / scaledBackgroundRect.width();
            const float v0 = 1.0f - y0 / scaledBackgroundRect.height();
            const float u1 = x1 / scaledBackgroundRect.width();
            const float v1 = 1.0f - y1 / scaledBackgroundRect.height();

            // first triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            map[vboIndex++] = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        vbo->unmap();
    } else {
        qCWarning(KWIN_LIQUIDGLASS) << "Failed to map vertex buffer";
        return;
    }

    vbo->bindArrays();

    // plasma-glass: the liquid's surface, for the bevel pass to lean and clear the glass by (what its slope and height
    // are multiplied by; 0: still). On frosted glass the waves go beneath the frost: the background, bent by them and lit
    // in shards of colour where they crest, is what the blur's passes frost (and what its bevel shows sharp), and they
    // don't lean the glass on top.
    QVector2D waves;
    GLTexture *frostSource = renderInfo.textures[0].get();
    if (glass) {
        const auto client = m_liquidGlassClients.find(w->pid());
        const double lean = m_settings.rippleLean.value_or(m_settings.liquid.amplitude);
        // (none in a settings window: it would hardly show under the tint, and one this big sloshes on for 7 s)
        if (lean > 0 && !glass->sheet) {
            const GlassLiquid::Place place{glass->frame, glass->glass, glass->middle, glass->corners, backgroundRect};
            if (const std::optional<double> shown = m_liquid.run(blurInfo.pool, client != m_liquidGlassClients.end() ? &client->second : nullptr, place, m_frameTime, vbo)) {
                if (*shown > 0) {
                    waves = QVector2D(lean / s_liquidSteep, lean) * *shown;
                }
                w->addRepaintFull(); // it moves on, whether or not the window draws anything new
            }
        }
        glass->waves = waves;
        if (glass->frosted && waves.x() > 0) {
            const RectF within = RectF(backgroundRect).translated(-w->frameGeometry().topLeft());
            if (GLTexture *lit = m_liquid.underlay(blurInfo.pool, frostSource, within, glass->frosted->underlay, waves.x(), viewport.scale(), vbo)) {
                frostSource = lit;
            }
            waves = QVector2D();
        }
    }

    // The downsample pass of the dual Kawase algorithm: the background will be scaled down 50% every iteration.
    {
        ShaderManager::instance()->pushShader(m_downsamplePass.shader.get());

        QMatrix4x4 projectionMatrix;
        projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

        m_downsamplePass.shader->setUniform(m_downsamplePass.mvpMatrixLocation, projectionMatrix);
        m_downsamplePass.shader->setUniform(m_downsamplePass.offsetLocation, offset);

        for (size_t i = 1; i < renderInfo.framebuffers.size(); ++i) {
            const auto &read = renderInfo.framebuffers[i - 1];
            const auto &draw = renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_downsamplePass.shader->setUniform(m_downsamplePass.halfpixelLocation, halfpixel);
            // (only glass with a shape of its own may have fetched more than what's behind its frame)
            const bool past = glass && glass->shaped && i == 1 && backgroundRect != frameRect;
            m_downsamplePass.shader->setUniform(m_downsamplePass.beyondLocation, past ? float(glass->beyond) : 1.0f);
            if (past) {
                const Rect in = frameRect.translated(-backgroundRect.topLeft());
                m_downsamplePass.shader->setUniform(m_downsamplePass.withinLocation, QVector4D(double(in.left()) / backgroundRect.width() + halfpixel.x(),
                                                                                               1 - double(in.bottom()) / backgroundRect.height() + halfpixel.y(),
                                                                                               double(in.right()) / backgroundRect.width() - halfpixel.x(),
                                                                                               1 - double(in.top()) / backgroundRect.height() - halfpixel.y()));
            }

            (i == 1 ? frostSource : read->colorAttachment())->bind();

            GLFramebuffer::pushFramebuffer(draw.get());
            vbo->draw(GL_TRIANGLES, 0, 6);
        }

        ShaderManager::instance()->popShader();
    }

    // The upsample pass of the dual Kawase algorithm: the background will be scaled up 200% every iteration.
    {
        ShaderManager::instance()->pushShader(m_upsamplePass.shader.get());

        QMatrix4x4 projectionMatrix;
        projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

        m_upsamplePass.shader->setUniform(m_upsamplePass.mvpMatrixLocation, projectionMatrix);
        m_upsamplePass.shader->setUniform(m_upsamplePass.offsetLocation, offset);

        for (size_t i = renderInfo.framebuffers.size() - 1; i > 1; --i) {
            GLFramebuffer::popFramebuffer();
            const auto &read = renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);

            read->colorAttachment()->bind();

            vbo->draw(GL_TRIANGLES, 0, 6);
        }

        ShaderManager::instance()->popShader();
    }

    const float modulation = opacity * opacity;

    if (const BorderRadius cornerRadius = w->window()->borderRadius(); !cornerRadius.isNull() && !glass) {
        ShaderManager::instance()->pushShader(m_roundedOnscreenPass.shader.get());

        QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
        projectionMatrix.translate(scaledBackgroundRect.x(), scaledBackgroundRect.y());

        GLFramebuffer::popFramebuffer();
        const auto &read = renderInfo.framebuffers[1];

        const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                  0.5 / read->colorAttachment()->height());

        const RectF transformedRect = RectF{
            w->frameGeometry().x() + data.xTranslation(),
            w->frameGeometry().y() + data.yTranslation(),
            w->frameGeometry().width() * data.xScale(),
            w->frameGeometry().height() * data.yScale(),
        };
        const RectF nativeBox = transformedRect
                                    .scaled(viewport.scale())
                                    .rounded()
                                    .translated(-scaledBackgroundRect.topLeft());
        const BorderRadius nativeCornerRadius = cornerRadius.scaled(viewport.scale()).rounded();

        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.mvpMatrixLocation, projectionMatrix);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.colorMatrixLocation, m_colorMatrix);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.halfpixelLocation, halfpixel);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.offsetLocation, offset);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.boxLocation, QVector4D(nativeBox.horizontalCenter(), nativeBox.verticalCenter(), nativeBox.width() * 0.5, nativeBox.height() * 0.5));
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.cornerRadiusLocation, nativeCornerRadius.toVector());
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.opacityLocation, modulation);

        read->colorAttachment()->bind();

        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        vbo->draw(GL_TRIANGLES, 6, vertexCount);

        glDisable(GL_BLEND);

        ShaderManager::instance()->popShader();
    } else if (glass) {
        GLFramebuffer::popFramebuffer();
        drawBevel(viewport, *glass, renderInfo.framebuffers[1]->colorAttachment(), frostSource, offset, waves, vertexCount, vbo);
    } else {
        ShaderManager::instance()->pushShader(m_onscreenPass.shader.get());

        QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
        projectionMatrix.translate(scaledBackgroundRect.x(), scaledBackgroundRect.y());

        GLFramebuffer::popFramebuffer();
        const auto &read = renderInfo.framebuffers[1];

        const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                  0.5 / read->colorAttachment()->height());

        m_onscreenPass.shader->setUniform(m_onscreenPass.mvpMatrixLocation, projectionMatrix);
        m_onscreenPass.shader->setUniform(m_onscreenPass.colorMatrixLocation, m_colorMatrix);
        m_onscreenPass.shader->setUniform(m_onscreenPass.halfpixelLocation, halfpixel);
        m_onscreenPass.shader->setUniform(m_onscreenPass.offsetLocation, offset);

        read->colorAttachment()->bind();

        if (modulation < 1.0) {
            glEnable(GL_BLEND);
            glBlendColor(0, 0, 0, modulation);
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
        }

        vbo->draw(GL_TRIANGLES, 6, vertexCount);

        if (modulation < 1.0) {
            glDisable(GL_BLEND);
        }

        ShaderManager::instance()->popShader();
    }

    if (m_noiseStrength > 0 && !glass) {
        // Apply an additive noise onto the blurred image. The noise is useful to mask banding
        // artifacts, which often happens due to the smooth color transitions in the blurred image.

        glEnable(GL_BLEND);
        if (opacity < 1.0) {
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE);
        } else {
            glBlendFunc(GL_ONE, GL_ONE);
        }

        if (GLTexture *noiseTexture = ensureNoiseTexture()) {
            ShaderManager::instance()->pushShader(m_noisePass.shader.get());

            QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
            projectionMatrix.translate(scaledBackgroundRect.x(), scaledBackgroundRect.y());

            m_noisePass.shader->setUniform(m_noisePass.mvpMatrixLocation, projectionMatrix);
            m_noisePass.shader->setUniform(m_noisePass.noiseTextureSizeLocation, QVector2D(noiseTexture->width(), noiseTexture->height()));

            noiseTexture->bind();

            vbo->draw(GL_TRIANGLES, 6, vertexCount);

            ShaderManager::instance()->popShader();
        }

        glDisable(GL_BLEND);
    }

    vbo->unbindArrays();
}

bool LiquidGlassEffect::isActive() const
{
    return m_valid && !effects->isScreenLocked();
}

bool LiquidGlassEffect::blocksDirectScanout() const
{
    return false;
}

} // namespace KWin

#include "moc_liquidglass.cpp"
