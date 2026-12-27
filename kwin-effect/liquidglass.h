/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "effect/effect.h"
#include "effect/effectwindow.h"
#include "glassliquid.h"
#include "glassmotion.h"
#include "glassoutline.h"
#include "glasssettings.h"
#include "input_event_spy.h"
#include "opengl/glutils.h"
#include "scene/item.h"

#include <QDBusContext>
#include <QHash>
#include <QList>

#include <optional>
#include <unordered_map>

namespace KWin
{

class BackgroundEffectItem;

struct BlurRenderData
{
    /// Temporary render targets needed for the Dual Kawase algorithm, the first texture
    /// contains not blurred background behind the window, it's cached.
    std::vector<std::unique_ptr<GLTexture>> textures;
    std::vector<std::unique_ptr<GLFramebuffer>> framebuffers;
};

struct BlurEffectData
{
    /// The region that should be blurred behind the window
    std::optional<RegionF> content;

    /// The region that should be blurred behind the frame
    std::optional<RegionF> frame;

    /**
     * The render data per render view, as they can have different
     *  color spaces and even different windows on them
     */
    std::unordered_map<RenderView *, BlurRenderData> render;

    std::unique_ptr<BackgroundEffectItem> blurItem;

    /// plasma-glass: the whole window is a sheet of glass (GlassSettings::Sheets)
    bool sheet = false;

    /// plasma-glass: its liquid; its edges; and the window as it draws itself, for the effect to put on its glass
    /// (shaders/window.frag)
    LiquidGlassPool pool;
    LiquidGlassSkin skin;
    LiquidGlassBubble bubble;
    BorderRadius corners; // as they were last read off its blur region, for the glass next to it
    std::unique_ptr<GLTexture> windowTexture;
    std::unique_ptr<GLFramebuffer> windowFramebuffer;
    bool windowChanged = true; // it has drawn something new since
    double windowOpacity = 1; // its own, when that was taken
    double windowCrossFade = 0; // how far KWin had faded its old picture out by then
    ItemEffect windowEffect;

    /// where the light on its rim was when it was last drawn (px on the desktop)
    std::optional<QPointF> litFrom;
};

/// plasma-glass: a glass as it's drawn in this frame: blur() draws the frosted background in it, then the window goes over
/// that and the light on its rim over the window (glasswindows.cpp works it out, glassdraw.cpp draws it)
struct LiquidGlassPlan
{
    BlurEffectData *data;
    const GlassSettings::FrostedGlass *frosted; // it has its waves beneath the frost
    const GlassSettings::Frame *style; // what its frame is drawn with, if that's the style's
    RectF frame; // the window's own, logical px
    RectF glass; // and the glass: that, but while it's a bubble only part of it, or outside it
    QPointF middle; // the spot of the window that goes in the glass's middle
    BorderRadius corners; // the frame's
    bool docked = false; // it's a panel against the screen's edge
    bool sheet = false; // it's a whole window (drawSheet()), and that much of its background is there to be fetched
    Rect within; // (logical px)
    Rect area; // the background it's drawn on, logical px
    Rect background; // and device px
    // How much of what's past the frame goes into its frost. At rest there's none of that, only the frame's edge going
    // on; how much more is fetched while it moves changes from one frame to the next, and all of the glass would change
    // its shade with it. So it fades out as the glass comes home.
    double beyond = 0;
    QVector4D bevel; // logical px: width, refraction, dispersion; sharpness at the edge
    LiquidGlassOutline outline;
    float opacity;
    QVector2D waves; // what the liquid's slope and height are multiplied by (0: still)
    bool shaped; // the effect draws the window's glass itself (drawShaped()), in a shape of its own
    QVector4D frameBox; // the window's own frame, as the outline's box, and its corners
    QVector4D frameCorners;
    bool rim;
    GLTexture *blurred = nullptr; // what's behind it, frosted, at half size, once that's drawn
};

class LiquidGlassEffect : public KWin::Effect, public InputEventSpy, protected QDBusContext
{
    Q_OBJECT

public:
    LiquidGlassEffect();
    ~LiquidGlassEffect() override;

    static bool supported();
    static bool enabledByDefault();

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data) override;
    void prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data) override;
    void paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const Region &deviceRegion, LogicalOutput *screen) override;
    void postPaintScreen() override;
    void drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data) override;

    bool provides(Feature feature) override;
    bool isActive() const override;

    int requestedEffectChainPosition() const override
    {
        return 20;
    }

    bool eventFilter(QObject *watched, QEvent *event) override;

    bool blocksDirectScanout() const override;

    // plasma-glass: a press on a Liquid Glass surface presses on its liquid until the button comes up, and
    // follows the pointer while it's held (the events' own times, as the pointer device took them)
    void pointerMotion(PointerMotionEvent *event) override;
    void pointerButton(PointerButtonEvent *event) override;

public Q_SLOTS:
    void slotWindowAdded(KWin::EffectWindow *w);
    void slotWindowClosed(KWin::EffectWindow *w);
    void slotWindowDeleted(KWin::EffectWindow *w);
    void slotViewRemoved(KWin::RenderView *view);
#if KWIN_BUILD_X11
    void slotPropertyNotify(KWin::EffectWindow *w, long atom);
#endif
    void setupDecorationConnections(EffectWindow *w);
    void slotLevelShown(const QString &icon, int level, int most);

    // plasma-glass, on D-Bus as org.kde.KWin.LiquidGlass at /org/kde/KWin/LiquidGlass: the caller's Liquid
    // Glass windows get the liquid, which sloshes as they move; while busy, a stretch of the rim (side 0
    // left .. 3 bottom, peaking at px along it; -1 for a third of the way) pushes into it again and again,
    // and the waves bend what's behind the glass as its bevel does. KRunner calls it as it shows, and as it
    // gets busy or done.
    Q_SCRIPTABLE void Stir(bool busy, int side, double at);
    // the build running (tools/kwin-effect.sh names each one), so a swap can be checked
    Q_SCRIPTABLE QString Build() const;
    // with KWIN_LIQUID_GLASS_CLOCK=step, the glass's clock goes on by that much and stands still again
    Q_SCRIPTABLE void Advance(double milliseconds);

private:
    void initBlurStrengthValues();
    RegionF blurRegion(EffectWindow *w) const;
    RegionF decorationBlurRegion(const EffectWindow *w) const;
    bool decorationSupportsBlurBehind(const EffectWindow *w) const;
    bool shouldBlur(const RenderViewport &viewport, const EffectWindow *w, int mask, const WindowPaintData &data) const;
    bool isSheet(EffectWindow *w) const;
    BorderRadius sheetCorners(const EffectWindow *w, const RectF &frame, double zoom, bool (&flush)[4]) const;
    void relight(EffectWindow *w, const BlurEffectData &data);
    void updateBlurRegion(EffectWindow *w);
    void blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data);
    GLTexture *ensureNoiseTexture();

    // plasma-glass: glasswindows.cpp
    std::optional<LiquidGlassPlan> planGlass(const RenderViewport &viewport, EffectWindow *w, BlurEffectData &info, const RegionF &blurShape, const Region &deviceRegion, const WindowPaintData &data);
    void dropWindowTexture(BlurEffectData &info);
    RectF frameOf(const EffectWindow *w, const BlurEffectData &data) const;
    RectF glassOf(const EffectWindow *w, const BlurEffectData &data) const;
    void stepSkin(EffectWindow *w, BlurEffectData &data);
    bool bubbles(EffectWindow *w) const;
    void riseAsBubble(EffectWindow *w, BlurEffectData &data);
    int sideOf(EffectWindow *w, const RectF &frame) const;
    void findSource(EffectWindow *w, const RectF &frame, LiquidGlassBubble &bubble) const;
    bool splitsOff(const EffectWindow *w) const;
    std::optional<RectF> panelAcross(const EffectWindow *w, bool top) const;
    void seatOsd(EffectWindow *w);
    LiquidGlassNeck neckOf(const EffectWindow *w, const BlurEffectData &data) const;
    // glassdraw.cpp
    void drawBevel(const RenderViewport &viewport, LiquidGlassPlan &plan, GLTexture *blurred, GLTexture *sharp, float offset, const QVector2D &waves, int vertexCount, GLVertexBuffer *vbo);
    void drawRim(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, const LiquidGlassPlan &plan);
    bool drawShaped(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, WindowPaintData &data, const LiquidGlassPlan &plan);
    bool drawSheet(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, WindowPaintData &data, const LiquidGlassPlan &plan);
    bool takeWindow(EffectWindow *w, BlurEffectData &info, const RectF &window, double scale, double crossFade);
    std::optional<int> uploadRects(const Region &deviceRegion, const Rect &deviceRect, const QPointF &origin, const Rect &hole = Rect());
    // glassinput.cpp
    void stepLight();
    bool rimChanges(const RectF &glass, const QPointF &from, const QPointF &to) const;

private:
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int colorMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
    } m_onscreenPass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int colorMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
        int boxLocation;
        int cornerRadiusLocation;
        int opacityLocation;
    } m_roundedOnscreenPass;

    GlassSettings m_settings;
    GlassLiquid m_liquid{m_settings};
    GlassPass m_bevelPass; // the blur seen through the glass's bevel (shaders/onscreen_bevel.frag)
    GlassPass m_windowPass; // the glass, and what the window has on it (shaders/window.frag)
    GlassPass m_sheetPass; // a whole window on it (shaders/sheet.frag)
    GlassPass m_rimPass; // the light on its rim, over the window (shaders/rim.frag)
    Region m_painted; // what of the screen is being painted, device px
    std::unordered_map<EffectWindow *, double> m_added; // s: when the windows not drawn yet came
    std::unordered_map<EffectWindow *, EffectWindowDeletedRef> m_sinking; // closed windows, kept while they sink
    std::optional<LiquidGlassPlan> m_drawn; // the glass blur() has just drawn
    LiquidGlassFollower m_lightX, m_lightY; // the light, trailing the pointer a little
    double m_lightTime = -1; // s: when it was there
    EffectWindow *m_clickWindow = nullptr; // the window a held click presses on
    double m_lastMotion = -1; // s: the pointer's last move
    std::unordered_map<pid_t, LiquidGlassClient> m_liquidGlassClients;
    QHash<QString, int> m_levels; // what the volume's popup has last shown, by what it's of
    double m_frameTime = 0; // s, monotonic: when the frame being painted is due on screen

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
        int withinLocation;
        int beyondLocation;
    } m_downsamplePass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
    } m_upsamplePass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int noiseTextureSizeLocation;

        std::unique_ptr<GLTexture> noiseTexture;
        qreal noiseTextureScale = 1.0;
        int noiseTextureStength = 0;
    } m_noisePass;

    bool m_valid = false;
#if KWIN_BUILD_X11
    long net_wm_blur_region = 0;
#endif
    RenderView *m_currentView = nullptr;

    QMatrix4x4 m_colorMatrix;
    size_t m_iterationCount; // number of times the texture will be downsized to half size
    int m_offset;
    int m_expandSize;
    int m_noiseStrength;

    struct OffsetStruct
    {
        float minOffset;
        float maxOffset;
        int expandSize;
    };

    QList<OffsetStruct> blurOffsets;

    struct BlurValuesStruct
    {
        int iteration;
        float offset;
    };

    QList<BlurValuesStruct> blurStrengthValues;

    QMap<EffectWindow *, QMetaObject::Connection> windowBlurChangedConnections;
    std::unordered_map<EffectWindow *, BlurEffectData> m_windows;
};

inline bool LiquidGlassEffect::provides(Effect::Feature feature)
{
    if (feature == Blur) {
        return true;
    }
    return KWin::Effect::provides(feature);
}

} // namespace KWin
