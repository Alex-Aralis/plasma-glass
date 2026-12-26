/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "effect/effect.h"
#include "effect/effectwindow.h"
#include "input_event_spy.h"
#include "opengl/glutils.h"
#include "scene/item.h"

#include <QDBusContext>
#include <QList>

#include <deque>
#include <functional>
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

// plasma-glass: the liquid in a Liquid Glass window that asked for one over D-Bus (KRunner, Stir()): shallow
// water simulated on the GPU (shaders/fluid.frag), stirred while the window is busy and sloshing as it
// moves. It runs in two layers, as on real water long waves run faster than short ones: ripples, the short
// waves the busy push makes, and swell, the long ones the window's moves set sloshing.
struct LiquidGlassLayer
{
    std::unique_ptr<GLTexture> textures[2]; // each cell's height and its right and bottom faces' velocity, in turns
    std::unique_ptr<GLFramebuffer> framebuffers[2];
    int current = 0; // which texture holds the state now
};

// a critically damped follower of where the glass is or how big: it smooths the steps a window moves in (a
// pointer's 60 Hz against faster frames), and its speed and acceleration are what the liquid feels
struct LiquidGlassFollower
{
    double x = 0;
    double v = 0;
    double target = 0;
};

struct LiquidGlassFluid
{
    LiquidGlassLayer ripples;
    LiquidGlassLayer swell;
    double time = 0; // s, monotonic: how far it has run
    double liveUntil = 0; // s: until then it runs and the window repaints (anything that stirs it extends this)
    LiquidGlassFollower x, y, width, height; // the glass's place and size, logical px
    // the busy push under way: when it began (s; -1: none), how long until the next (s), how long it takes
    // to push in (s), how fast it pushes in at its fastest (px/s; or how hard it presses), and where
    double pushStart = -1;
    double pushInterval = 0;
    double pushIn = 0;
    double pushStrength = 0;
    int pushSide = 0;
    double pushAt = 0; // px along the side
    quint32 pushes = 0; // how many so far: each one's jitter
    double breeze = 0; // how strong the breeze is now (0..1: it rises while busy, and dies down after)
    double born = 0; // s: when the liquid was poured, which the breeze's gusts count from
    // the glass's acceleration as each layer feels it (px/s^2): smoothed over about the time a wave as wide
    // as [Ripple] width takes to pass, so a quick jolt doesn't shake the liquid in short waves
    QVector2D ripplesAccel;
    QVector2D swellAccel;
};

// what a client asked for: whether its window is busy, and where the pushes land (side 0 left .. 3 bottom,
// px along it; -1: a third of the way)
struct LiquidGlassClient
{
    bool busy = false;
    int side = 0;
    double at = -1;
};

// a glass's outline as shaders/outline.glsl takes it, device px from the top left of the background it's drawn on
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
    QVector3D level;
    QVector3D share;
    QVector3D over; // 1: it splits off that one; 2: that one splits off it (below 0: to the left of it or above)
};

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

    /// plasma-glass: the liquid, and its surface's slope at half size while it moves
    std::unique_ptr<LiquidGlassFluid> fluid;
    std::unique_ptr<GLTexture> wavesTexture;
    std::unique_ptr<GLFramebuffer> wavesFramebuffer;
    /// and on Liquid Glass Light, the background with the waves in it, for the blur to frost
    std::unique_ptr<GLTexture> underlayTexture;
    std::unique_ptr<GLFramebuffer> underlayFramebuffer;
    /// a click pressing on its liquid: when the button went down and when it came up (s, monotonic, the input
    /// events' own times; -1: not yet, or no click), and where the pointer has been since (px in the glass,
    /// from its top left as it was pressed, `origin`), and when: the press follows it while held, like a
    /// finger drawn through the liquid. It trails the liquid's steps by `lag` s (-1: not measured yet), so
    /// it stays on the path the events have drawn; `seen`: the newest event a frame has measured that by.
    struct
    {
        double down = -1;
        double up = -1;
        QPointF origin;
        std::deque<std::pair<double, QPointF>> path;
        double lag = -1;
        double seen = -1;
    } click;

    /// its edges, and the window as it draws itself, for the effect to bend to them (shaders/window.frag)
    LiquidGlassSkin skin;
    LiquidGlassBubble bubble;
    BorderRadius corners; // as they were last read off its blur region, for the glass next to it
    std::unique_ptr<GLTexture> windowTexture;
    std::unique_ptr<GLFramebuffer> windowFramebuffer;
    bool windowChanged = true; // it has drawn something new since
    double windowOpacity = 1; // its own, when that was taken
    ItemEffect windowEffect;

    /// where the light on its rim was when it was last drawn (px on the desktop)
    std::optional<QPointF> litFrom;
};

// plasma-glass: a glass blur() has drawn, for the window and the light on its rim to be drawn over it
struct LiquidGlassDrawn
{
    BlurEffectData *data;
    RectF glass; // logical px
    Rect area; // the background it's drawn on, logical px
    Rect background; // and device px
    LiquidGlassOutline outline;
    float opacity;
    QVector2D waves; // what the liquid's slope and height are multiplied by (0: still)
    bool shaped; // the window has to be bent to the outline
    QVector4D frame; // the window's own frame (as the outline's box) and its corners: the glass's too, but
    QVector4D frameCorners; // while it's a bubble
    QVector2D middle; // which spot of the window goes in the glass's middle then: how far off the frame's (device px)
    bool rim;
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

    // plasma-glass, on D-Bus as org.kde.KWin.LiquidGlass at /org/kde/KWin/LiquidGlass: the caller's Liquid
    // Glass windows get the liquid, which sloshes as they move; while busy, a stretch of the rim (side 0
    // left .. 3 bottom, peaking at px along it; -1 for a third of the way) pushes into it again and again,
    // and the waves bend what's behind the glass as its bevel does. KRunner calls it as it shows, and as it
    // gets busy or done.
    Q_SCRIPTABLE void Stir(bool busy, int side, double at);
    // the build running (tools/kwin-effect.sh names each one), so a swap can be checked
    Q_SCRIPTABLE QString Build() const;

private:
    void initBlurStrengthValues();
    RegionF blurRegion(EffectWindow *w) const;
    RegionF decorationBlurRegion(const EffectWindow *w) const;
    bool decorationSupportsBlurBehind(const EffectWindow *w) const;
    bool shouldBlur(const EffectWindow *w, int mask, const WindowPaintData &data) const;
    void updateBlurRegion(EffectWindow *w);
    void blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const Region &deviceRegion, WindowPaintData &data);
    GLTexture *ensureNoiseTexture();
    void updateLiquidGlass();
    void drawRim(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, const LiquidGlassDrawn &drawn);
    bool drawShaped(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, const Region &deviceRegion, WindowPaintData &data, const LiquidGlassDrawn &drawn);
    std::optional<int> uploadRects(const Region &deviceRegion, const Rect &deviceRect, const QPointF &origin, const Rect &hole = Rect());
    std::unique_ptr<GLShader> glassShader(const QString &vertexFile, const QString &fragmentFile) const;
    RectF frameOf(const EffectWindow *w, const BlurEffectData &data) const;
    RectF glassOf(const EffectWindow *w, const BlurEffectData &data) const;
    void stepSkin(EffectWindow *w, BlurEffectData &data);
    bool bubbles(EffectWindow *w) const;
    void riseAsBubble(EffectWindow *w, BlurEffectData &data);
    int sideOf(EffectWindow *w, const RectF &frame) const;
    void findSource(EffectWindow *w, const RectF &frame, LiquidGlassBubble &bubble) const;
    LiquidGlassNeck neckOf(const EffectWindow *w, const BlurEffectData &data) const;
    bool rimChanges(const RectF &glass, const QPointF &from, const QPointF &to) const;
    std::optional<double> runLiquid(BlurEffectData &data, const LiquidGlassClient *client, const RectF &glass, const RectF &drop, const QPointF &middle, const BorderRadius &corners, const Rect &background, GLVertexBuffer *vbo);
    void stepLiquid(LiquidGlassLayer &layer, const QSize &cells, double cell, double span, double maxStep, const std::function<void(double t0, double dt)> &uniforms, GLVertexBuffer *vbo);
    double liquidSettleTime(const RectF &glass) const;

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

    // the uniforms of shaders/outline.glsl
    struct OutlineLocations
    {
        struct Shape
        {
            int box, corners, pull, bulge;
        };
        Shape own;
        Shape next[3];
        int neck[3];
        int soft, nexts, level, share, over;
        void find(GLShader *shader);
        void set(GLShader *shader, const LiquidGlassOutline &outline, int count) const;
    };

    // plasma-glass: the blur seen through the bevel of a dark Liquid Glass surface
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int colorMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
        OutlineLocations outline;
        int opacityLocation;
        int sizeLocation;
        int bevelLocation;
        int sharpUnitLocation;
        int wavesUnitLocation;
        int rippleLocation;
        int noiseUnitLocation;
        int noiseSizeLocation;
    } m_bevelOnscreenPass;
    // the light on its rim, over the window (shaders/rim.frag)
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int sizeLocation;
        OutlineLocations outline;
        int opacityLocation;
        int rimLocation;
        int lightLocation;
        int fallLocation;
        int wavesLocation;
        int wavesUnitLocation;
    } m_rimPass;
    // the window itself, bent to the glass's outline (shaders/window.frag)
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        OutlineLocations outline;
        int frameLocation;
        int frameRadiusLocation;
        int bubbleLocation;
        int settledLocation;
        int middleLocation;
        int windowUnitLocation;
        int windowMatrixLocation;
        int areaLocation;
        int hairlineLocation;
        int joinedLocation;
        int opacityLocation;
        int brightnessLocation;
    } m_windowPass;
    // the liquid: a step of one layer (shaders/fluid.frag), and its surface (shaders/surface.frag)
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int glassLocation;
        int cornersLocation;
        int cellLocation;
        int timingLocation;
        int dampingLocation;
        int accelLocation;
        int pushLocation;
        int pressLocation;
        int clickLocation;
        int clickFingerLocation;
        int breezeLocation;
        int shoreLocation;
        int bedLocation;
    } m_fluidPass;
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int ripplesLocation;
        int swellLocation;
        int ripplesCellLocation;
        int swellCellLocation;
        int originLocation;
        int areaLocation;
        int gainLocation;
    } m_surfacePass;
    // Liquid Glass Light and Dark Frost: the waves beneath the frost (shaders/underlay.frag)
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int sizeLocation;
        int originLocation;
        int areaLocation;
        int leanLocation;
        int lightLocation;
        int timeLocation;
        int texUnitLocation;
        int wavesUnitLocation;
    } m_underlayPass;
    void loadLiquidGlassSettings();
    QString m_plasmarc; // the Plasma style is set in there
    QString m_glassrc; // plasma-glass's own settings (plasma-glass-tune edits them)
    bool m_liquidGlass = false; // it's the dark Liquid Glass
    // a style whose waves go beneath the frost (Liquid Glass Light, Liquid Glass Dark Frost): its bevel, as
    // m_bevel; its frost, as m_frost; and its waves beneath the frost: logical px what's behind is seen from
    // further in where one leans fully, how bright the foil's colours are, its shards' size (logical px), how
    // saturated they are
    struct FrostedGlass
    {
        QVector4D bevel;
        int frost;
        QVector4D underlay;
        bool operator==(const FrostedGlass &) const = default;
    };
    FrostedGlass m_light;
    FrostedGlass m_darkFrost;
    const FrostedGlass *m_frosted = nullptr; // the one in use, if it's one of those
    QVector4D m_bevel; // logical px: width, refraction, dispersion; sharpness at the edge
    int m_frost; // its blur strength, at most (as BlurStrength)
    // KWIN_LIQUID_GLASS_RIPPLE: how far the liquid's waves lean the glass, against the bevel's edge (0: not
    // at all), and how far their colours part (logical px each way where a wave leans it fully), over
    // plasma-glassrc's [Ripple] amplitude and aberration
    std::optional<double> m_rippleLean;
    std::optional<double> m_rippleDispersion;
    // the liquid's settings: plasma-glassrc's [Ripple] group (plasma-glass-tune edits it), followed live
    struct
    {
        double speed = 120; // px/s the ripples run at
        double width = 21; // px: half the width of a push's wave
        double interval = 1.2; // s from one push to the next
        double damping = 36; // s the ripples take to fall by e
        double reflection = 0.3; // how much of a ripple the rim sends back
        double amplitude = 1; // how far a fresh wave's steepest slope leans the glass, against the bevel's edge
        double aberration = 3; // px the colours part each way where a wave leans the glass fully
        double strike = 1; // px of the side that moves as one
        double jitter = 0.6; // how much each push differs: when, how hard, how wide, where
        double chop = 0.3; // how hard the breeze blows while busy, raising small waves all over
        double chopScale = 40; // px: how big its gusts are
        double shore = 8; // px the liquid's edge wanders either way, in from the rim (0: it follows the rim)
        double shoreScale = 120; // px: how long its bends are
        double floor = 0.35; // how much deeper or shallower the liquid gets (0..0.8 of the average: 0 flat), so
                             // waves bend as they cross
        double floorScale = 220; // px: how long its swells are
        bool press = false; // the pushes press on the surface beside the side, rather than push the side in
        double momentum = 1; // how much the window's moves slosh the liquid
        double sloshSpeed = 900; // px/s the long waves run at
        double sloshDamping = 1.5; // s the sloshing takes to fall by e
        double click = 1; // how hard a click presses on the liquid of the glass it lands on (0: not at all)
        double clickWidth = 24; // px: how wide the press is (a Gaussian's 1/e radius)
    } m_liquid;
    // the light on the rim: plasma-glassrc's [Rim] group
    struct RimLight
    {
        bool followPointer = false; // it comes from the pointer, not from a fixed side
        double angle = -45; // degrees clockwise from the top: where it comes from while it's fixed
        double strength = 1; // how bright (0: none)
        double opposite = 0.5; // how much of it shows on the far side
        double width = 1.2; // logical px: the bright line's
        bool operator==(const RimLight &) const = default;
    };
    RimLight m_rimLight;
    // the glass's shape: plasma-glassrc's [Shape] group
    struct Shape
    {
        double soft = 1; // how soft its corners are (0: the style's quarter circles)
        double stretch = 1; // how far its edges trail when it moves (0: not at all)
        double merge = 0; // how strongly popups close together join as they come and go (0: not at all)
        bool operator==(const Shape &) const = default;
    };
    Shape m_shape;
    // [Shape] arrive: how windows KWin would slide in come and go
    enum class Arrive {
        Split, // they split off the panel or the screen's side
        Bubble, // they come up as bubbles
        Slide, // as KWin has it
    };
    Arrive m_arrive = Arrive::Split;
    Region m_painted; // what of the screen is being painted, device px
    std::unordered_map<EffectWindow *, double> m_added; // s: when the windows not drawn yet came
    std::unordered_map<EffectWindow *, EffectWindowDeletedRef> m_sinking; // closed windows, kept while they sink
    std::optional<LiquidGlassDrawn> m_drawn; // the glass blur() has just drawn
    LiquidGlassFollower m_lightX, m_lightY; // the light, trailing the pointer a little
    double m_lightTime = -1; // s: when it was there
    EffectWindow *m_clickWindow = nullptr; // the window a held click presses on
    const BlurEffectData *m_loggedLiquid = nullptr; // KWIN_LIQUID_GLASS_CLICK_LOG: the liquid the last click pressed on
    double m_lastMotion = -1; // s: the pointer's last move, and how long it goes between reports while it
    double m_motionInterval = 0.008; // moves (about: a moving average)
    std::unordered_map<pid_t, LiquidGlassClient> m_liquidGlassClients;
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
