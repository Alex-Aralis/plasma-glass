/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// What the glass looks like and how it behaves (plasma-glass): which of its Plasma Styles is in use (plasmarc), and
// ~/.config/plasma-glassrc, which plasma-glass-tune writes as you move its sliders. Both are followed live.
#pragma once

#include "glassmotion.h"
#include "glasspower.h"
#include "scene/borderradius.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector3D>
#include <QVector4D>

#include <cmath>
#include <optional>

namespace KWin
{

class GlassSettings : public QObject
{
    Q_OBJECT

public:
    GlassSettings();
    ~GlassSettings() override;

    /// whether the Plasma Style is one of plasma-glass's
    bool glass() const
    {
        return dark || frosted;
    }

    bool dark = false; // it's the dark Liquid Glass
    // a style whose waves go beneath the frost (Liquid Glass Light, Liquid Glass Dark Frost): its bevel and frost, as
    // below; and its waves beneath the frost: logical px what's behind is seen from further in where one leans
    // fully, how bright the foil's colours are, its shards' size (logical px), how saturated they are
    struct FrostedGlass
    {
        QVector4D bevel;
        int frost;
        QVector4D underlay;
        bool operator==(const FrostedGlass &) const = default;
    };
    const FrostedGlass *frosted = nullptr; // the one in use, if it's one of those
    // what the style draws its frames with (its liquidglassrc, by generate.py): the effect draws its glass the same way,
    // along the outline it gives it (shaders/window.frag). Logical px, and shares of 1
    struct Frame
    {
        double radius; // its corners
        double hairline; // how bright the line along its edge is
        double glow; // and what's inside that, fading over
        double glowDepth;
        double shadow; // how dark it is around it, fading over
        double shadowSize;
        bool operator==(const Frame &) const = default;
        /// whether a corner read off a blur region is this frame's. That's exact at scale 1, but on a screen scaled by a fraction
        /// the mask is stretched to the window's size: 26 px read as up to 31 at 1.1, while KRunner's results unfold
        bool isRadius(double r) const
        {
            return std::abs(r - radius) < radius / 4;
        }
    };
    Frame popup;
    Frame panel;
    /// the style's, for corners read off a window's blur region that are its own; nullptr: they're another's (a tooltip's)
    const Frame *frameWith(const BorderRadius &corners, bool isPanel) const;
    double brightest = 1; // what's behind the glass is dimmed to this at most, for the text on it (1: not at all)
    double dim = 1; // [Glass] dim: how much of that is done (0: none)
    double innerLine = 0; // how dark the line inside the rim is where that's bright
    QVector4D bevel; // logical px: width, refraction, dispersion; sharpness at the edge
    int frost; // its blur strength, at most (as BlurStrength)

    // KWIN_LIQUID_GLASS_RIPPLE: how far the liquid's waves lean the glass, against the bevel's edge (0: not at all),
    // and how far their colours part (logical px each way where a wave leans it fully), over [Ripple] amplitude and
    // aberration
    std::optional<double> rippleLean;
    std::optional<double> rippleDispersion;
    // [Ripple]: the liquid's
    struct Liquid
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
    };
    Liquid liquid;
    // [Rim]: the light on the rim
    struct RimLight
    {
        bool followPointer = false; // it comes from the pointer, not from a fixed side
        double angle = -45; // degrees clockwise from the top: where it comes from while it's fixed
        double strength = 1; // how bright (0: none)
        double opposite = 0.5; // how much of it shows on the far side
        double width = 1.2; // logical px: the bright line's
        bool operator==(const RimLight &) const = default;
    };
    RimLight rim;
    // [Shape]: the glass's shape
    struct Shape
    {
        double soft = 1; // how soft its corners are (0: the style's quarter circles)
        double stretch = 1; // how far its edges trail when it moves (0: not at all)
        double merge = 0; // how strongly popups close together join as they come and go (0: not at all)
        bool operator==(const Shape &) const = default;
    };
    Shape shape;
    // [Shape] arrive: how windows KWin would slide in come and go
    enum class Arrive {
        Split, // they split off the panel or the screen's side
        Bubble, // they come up as bubbles
        Slide, // as KWin has it
    };
    Arrive arrive = Arrive::Split;
    // [Shape] osd: where the volume's (and brightness's, ...) popup shows
    enum class Osd {
        Third, // a third of the way down the screen, from its top edge
        Top, // just below that edge, or a panel there
        Panel, // just over the bottom panel, and out of it
        Kde, // where KWin has it, two thirds down
    };
    Osd osd = Osd::Third;
    LiquidGlassBubble::Tuning tuning; // [Shape] foot, letGo, speed: and the way they do

    // [Windows]: whole windows that are glass too, title bar and all: System Settings and Plasma's own settings dialogs.
    // They paint themselves in the colour scheme's flat backgrounds; those turn into tinted glass (shaders/sheet.frag),
    // and what's on them stays
    struct Sheets
    {
        QStringList apps; // whose (window classes; none: no window is)
        double tint = 0.62; // how much of the background's own colour stays over the glass (1: all of it, no glass)
        double radius = 20; // logical px: their corners
        bool operator==(const Sheets &) const = default;
    };
    Sheets sheets;
    QList<QVector3D> papers; // the scheme's backgrounds (0..1), at most s_mostPapers
    static constexpr int s_mostPapers = 16;
    /// whether a window of this class (resource name and class, as KWin has it) is one of them
    bool isSheet(const QString &windowClass) const;

    // [Power] save: when to go easy on the battery ("profile": in the power-saver profile; "battery": on battery at all;
    // "always"; "never"). The light keeps to its fixed side then, so moving the pointer draws nothing, and the liquid
    // comes to rest sooner
    bool saving = false;

Q_SIGNALS:
    /// what's on screen is to be drawn again
    void changed();

private:
    void readStyle();
    void readGlass();
    void readColors();
    QString m_colors; // the colour scheme's in there
    QString m_plasmarc; // the Plasma style is set in there
    QString m_stylerc; // and that one's own numbers
    QString m_glassrc;
    GlassPower m_power;
    FrostedGlass m_light;
    FrostedGlass m_darkFrost;
};

} // namespace KWin
