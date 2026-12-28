/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glasssettings.h"

#include <KConfigGroup>
#include <KDirWatch>
#include <KSharedConfig>

#include <QColor>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace KWin
{

// plasma-glass's dark Liquid Glass Plasma style (theme/liquid-glass/generate.py): its glass rounds off at
// the edge, so the blur seen there is refracted and parts in colour, as through a lens. Its frames have
// rounded corners (generate.py R, 26 logical px; PANEL_R, 16, on the panel), which their mask, and so the
// blur region, leaves out.
static const QString s_liquidGlassTheme = QStringLiteral("liquid-glass");
// and Liquid Glass Light: its glass is frosted more and looks flat (a bevel only if [Light] asks for one),
// and the liquid's waves go beneath the frost: what's behind bends under them and an etched foil lights up
// in shards of colour where they crest, then the blur frosts it all. [Light] frost, refraction, diffraction,
// etch, saturation, bevelWidth, bevelRefraction, bevelDispersion, bevelSharpness
static const QString s_liquidGlassLightTheme = QStringLiteral("liquid-glass-light");
static const QVector4D s_lightBevel(24, 0, 0, 0);
static constexpr int s_lightFrost = 5;
static const QVector4D s_lightUnderlay(16, 1.2, 32, 0.8);
// and Liquid Glass Dark Frost, Light's glass in the dark: the same frost with the waves and the foil beneath
// it, under a dark tint. The foil's colours are fully saturated there: against the dark, Light's 0.8 came out
// a little paler and greyer. [DarkFrost], the same keys as [Light]
static const QString s_liquidGlassDarkFrostTheme = QStringLiteral("liquid-glass-dark-frost");
static const QVector4D s_darkFrostBevel(24, 0, 0, 0);
static constexpr int s_darkFrostFrost = 5;
static const QVector4D s_darkFrostUnderlay(16, 1.2, 32, 1);
// The glass's look comes from these defaults, then ~/.config/plasma-glassrc's [Glass] group (which
// plasma-glass-tune edits; followed live), then the environment, to tune without touching the file.
// The bevel: logical px wide; how far in what's behind is seen at the very edge (refraction), how far red
// and blue part there each way (dispersion); how much sharper the edge shows it (0..1).
// [Glass] bevelWidth, refraction, dispersion, sharpness; KWIN_LIQUID_GLASS_BEVEL=width,refraction,dispersion,sharpness
static const QVector4D s_liquidGlassBevel(24, 9, 2, 1);
// The glass is frosted lightly all over, so what's behind still shows through and the bevel bends that
// same frost: a blur strength (BlurStrength's 1..15) it never goes above. [Glass] frost; KWIN_LIQUID_GLASS_FROST
static constexpr int s_liquidGlassFrost = 2;

// Saving power: how long the ripples and the sloshing take to fall by e at most (s), and how much of a ripple the rim
// sends back at most; there's no breeze
static constexpr double s_savingDamping = 4;
static constexpr double s_savingReflection = 0.1;
static constexpr double s_savingSlosh = 0.5;

// What the styles' frames are drawn with, if the one in use doesn't say (it's older)
static constexpr GlassSettings::Frame s_popupFrame{26, 0.14, 0.04, 14, 0.24, 40};
static constexpr GlassSettings::Frame s_panelFrame{16, 0.14, 0.04, 8, 0.24, 24};
// Whole windows of glass: Plasma's own dialogs (a widget's, the panel's and the desktop's settings), System Settings (also
// as KRunner and the tray open single pages of it), and KDE's programs whose windows are controls, lists and text. Not
// Gwenview, Okular and Spectacle: a picture or a page often has large areas in just a window's background colour (a
// screenshot of a KDE window, white paper), and those would be glass. The patches to Breeze (GlassStyle) and
// qqc2-desktop-style (GlassParts) have the same list, for the rows
static const QStringList s_sheetApps{
    QStringLiteral("plasmashell"), QStringLiteral("systemsettings"), QStringLiteral("kcmshell6"),
    QStringLiteral("kinfocenter"), QStringLiteral("dolphin"), QStringLiteral("konsole"), QStringLiteral("kate"),
    QStringLiteral("kwrite"), QStringLiteral("ark"), QStringLiteral("kcalc"), QStringLiteral("kcharselect"),
    QStringLiteral("filelight"), QStringLiteral("kfind"), QStringLiteral("kdialog"), QStringLiteral("plasma-systemmonitor"),
    QStringLiteral("kwalletmanager5"), QStringLiteral("kmenuedit"), QStringLiteral("keditfiletype"),
    QStringLiteral("knewstuff-dialog6"), QStringLiteral("plasma-welcome"), QStringLiteral("xdg-desktop-portal-kde"),
    QStringLiteral("polkit-kde-authentication-agent-1"), QStringLiteral("ksshaskpass"), QStringLiteral("ksecretd"),
    QStringLiteral("ksecretprompter"), QStringLiteral("drkonqi")};
// How much of the text's colour the lit parts of a settings window have: under the pointer, and pressed or open
static constexpr float s_lit[] = {0.1f, 0.18f};

GlassSettings::GlassSettings()
    : bevel(s_liquidGlassBevel)
    , frost(s_liquidGlassFrost)
    , popup(s_popupFrame)
    , panel(s_panelFrame)
    , m_light{s_lightBevel, s_lightFrost, s_lightUnderlay}
    , m_darkFrost{s_darkFrostBevel, s_darkFrostFrost, s_darkFrostUnderlay}
{
    if (qEnvironmentVariableIsSet("KWIN_LIQUID_GLASS_RIPPLE")) {
        const QStringList ripple = qEnvironmentVariable("KWIN_LIQUID_GLASS_RIPPLE").split(QLatin1Char(','));
        rippleLean = ripple[0].toDouble();
        if (ripple.size() > 1) {
            rippleDispersion = ripple[1].toDouble();
        }
    }
    // Watched as files: the Plasma Style's settings page doesn't notify about the change
    const QString config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    m_plasmarc = config + QStringLiteral("/plasmarc");
    m_glassrc = config + QStringLiteral("/plasma-glassrc");
    KDirWatch::self()->addFile(m_plasmarc);
    m_colors = config + QStringLiteral("/kdeglobals");
    KDirWatch::self()->addFile(m_glassrc);
    KDirWatch::self()->addFile(m_colors);
    const auto configChanged = [this](const QString &path) {
        if (path == m_plasmarc || path == m_stylerc) {
            readStyle();
        } else if (path == m_colors) {
            readColors();
        } else if (path == m_glassrc) {
            readGlass();
        }
    };
    connect(KDirWatch::self(), &KDirWatch::dirty, this, configChanged);
    connect(KDirWatch::self(), &KDirWatch::created, this, configChanged);
    connect(KDirWatch::self(), &KDirWatch::deleted, this, configChanged);
    connect(&m_power, &GlassPower::changed, this, &GlassSettings::readGlass);
    readStyle();
    readGlass();
    readColors();
}

GlassSettings::~GlassSettings()
{
    KDirWatch::self()->removeFile(m_plasmarc);
    KDirWatch::self()->removeFile(m_glassrc);
    KDirWatch::self()->removeFile(m_colors);
    if (!m_stylerc.isEmpty()) {
        KDirWatch::self()->removeFile(m_stylerc);
    }
}

const GlassSettings::Frame *GlassSettings::frameWith(const BorderRadius &corners, bool isPanel) const
{
    if (isPanel) {
        return &panel;
    }
    double sum = 0;
    int round = 0;
    for (const double r : {corners.topLeft(), corners.topRight(), corners.bottomRight(), corners.bottomLeft()}) {
        sum += r;
        round += r > 0;
    }
    return round && popup.isRadius(sum / round) ? &popup : nullptr;
}

void GlassSettings::readStyle()
{
    KSharedConfig::Ptr plasmarc = KSharedConfig::openConfig(QStringLiteral("plasmarc"), KConfig::NoGlobals);
    plasmarc->reparseConfiguration();
    const QString style = plasmarc->group(QStringLiteral("Theme")).readEntry("name", QString());
    const bool isDark = style == s_liquidGlassTheme;
    const FrostedGlass *isFrosted = style == s_liquidGlassLightTheme ? &m_light : style == s_liquidGlassDarkFrostTheme ? &m_darkFrost : nullptr;
    const QString stylerc = isDark || isFrosted ? QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("plasma/desktoptheme/%1/liquidglassrc").arg(style)) : QString();
    if (stylerc != m_stylerc) {
        if (!m_stylerc.isEmpty()) {
            KDirWatch::self()->removeFile(m_stylerc);
        }
        if (!stylerc.isEmpty()) {
            KDirWatch::self()->addFile(stylerc);
        }
        m_stylerc = stylerc;
    }
    const KConfig config(stylerc.isEmpty() ? QStringLiteral("/dev/null") : stylerc, KConfig::SimpleConfig);
    const auto frame = [&config](const char *name, const Frame &fallback) {
        const KConfigGroup group = config.group(QLatin1String(name));
        return Frame{
            .radius = std::clamp(group.readEntry("radius", fallback.radius), 1.0, 48.0),
            .hairline = std::clamp(group.readEntry("hairline", fallback.hairline), 0.0, 1.0),
            .glow = std::clamp(group.readEntry("glow", fallback.glow), 0.0, 0.9),
            .glowDepth = std::clamp(group.readEntry("glowDepth", fallback.glowDepth), 1.0, 100.0),
            .shadow = std::clamp(group.readEntry("shadow", fallback.shadow), 0.0, 1.0),
            .shadowSize = std::clamp(group.readEntry("shadowSize", fallback.shadowSize), 1.0, 200.0),
        };
    };
    const Frame popupNow = frame("Popup", s_popupFrame), panelNow = frame("Panel", s_panelFrame);
    const KConfigGroup glass = config.group(QStringLiteral("Glass"));
    const double brightestNow = std::clamp(glass.readEntry("brightest", 1.0), 0.2, 1.0);
    const double innerLineNow = std::clamp(glass.readEntry("innerLine", 0.0), 0.0, 1.0);
    if (isDark != dark || isFrosted != frosted || popupNow != popup || panelNow != panel || brightestNow != brightest || innerLineNow != innerLine) {
        dark = isDark;
        frosted = isFrosted;
        popup = popupNow;
        panel = panelNow;
        brightest = brightestNow;
        innerLine = innerLineNow;
        Q_EMIT changed();
    }
}

// The flat colours windows paint their backgrounds in. Header is the title bar's too, and has others while its window
// isn't the active one
void GlassSettings::readColors()
{
    KSharedConfig::Ptr globals = KSharedConfig::openConfig(QStringLiteral("kdeglobals"));
    globals->reparseConfiguration();
    QList<QVector3D> now;
    const auto add = [&now](const KConfigGroup &group, const char *key) {
        const QColor color = group.readEntry(key, QColor());
        const QVector3D paper(color.redF(), color.greenF(), color.blueF());
        if (color.isValid() && !now.contains(paper) && now.size() < s_mostPapers) {
            now.append(paper);
        }
    };
    const KConfigGroup header = globals->group(QStringLiteral("Colors:Header"));
    for (const KConfigGroup &group : {globals->group(QStringLiteral("Colors:Window")), globals->group(QStringLiteral("Colors:View")), header, header.group(QStringLiteral("Inactive"))}) {
        add(group, "BackgroundNormal");
        add(group, "BackgroundAlternate");
    }
    // and Breeze's menus and frames, which are in between (Helper::frameBackgroundColor())
    if (now.size() >= 2 && now.size() < s_mostPapers) {
        const QColor view = globals->group(QStringLiteral("Colors:View")).readEntry("BackgroundNormal", QColor());
        now.append(now.first() + 0.3f * (QVector3D(view.redF(), view.greenF(), view.blueF()) - now.first()));
    }
    // and the rows that are lit, in lists, menus and System Settings' sidebar: that much of the text's colour on a view's
    // background, a header's, a page's or the menu's (GlassPart.qml and GlassStyle in patches/kde-plasma/systemsettings and
    // patches/kde-frameworks/qqc2-desktop-style)
    const QColor text = globals->group(QStringLiteral("Colors:View")).readEntry("ForegroundNormal", QColor());
    if (text.isValid() && !now.isEmpty()) {
        const QVector3D ink(text.redF(), text.greenF(), text.blueF());
        QList<QVector3D> under{now.last()};
        for (const KConfigGroup &group : {globals->group(QStringLiteral("Colors:View")), header, header.group(QStringLiteral("Inactive")), globals->group(QStringLiteral("Colors:Window"))}) {
            const QColor color = group.readEntry("BackgroundNormal", QColor());
            under.append(QVector3D(color.redF(), color.greenF(), color.blueF()));
        }
        for (const QVector3D &paper : std::as_const(under)) {
            for (const float share : s_lit) {
                const QVector3D lit = paper + share * (ink - paper);
                if (!now.contains(lit) && now.size() < s_mostPapers) {
                    now.append(lit);
                }
            }
        }
    }
    if (now != papers) {
        papers = now;
        Q_EMIT changed();
    }
}

bool GlassSettings::isSheet(const QString &windowClass) const
{
    const QStringList names = windowClass.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return std::any_of(names.begin(), names.end(), [this](const QString &name) {
        return sheets.apps.contains(name.section(QLatin1Char('.'), -1), Qt::CaseInsensitive) || sheets.apps.contains(name, Qt::CaseInsensitive);
    });
}

void GlassSettings::readGlass()
{
    KSharedConfig::Ptr glassrc = KSharedConfig::openConfig(QStringLiteral("plasma-glassrc"), KConfig::NoGlobals);
    glassrc->reparseConfiguration();
    const KConfigGroup glass = glassrc->group(QStringLiteral("Glass"));
    QVector4D bevelNow(glass.readEntry("bevelWidth", double(s_liquidGlassBevel.x())), glass.readEntry("refraction", double(s_liquidGlassBevel.y())),
                    glass.readEntry("dispersion", double(s_liquidGlassBevel.z())), glass.readEntry("sharpness", double(s_liquidGlassBevel.w())));
    int frostNow = glass.readEntry("frost", s_liquidGlassFrost);
    if (const QStringList env = qEnvironmentVariable("KWIN_LIQUID_GLASS_BEVEL").split(QLatin1Char(',')); env.size() == 4) {
        bevelNow = QVector4D(env[0].toFloat(), env[1].toFloat(), env[2].toFloat(), env[3].toFloat());
    }
    if (const int envFrost = qEnvironmentVariableIntValue("KWIN_LIQUID_GLASS_FROST"); envFrost > 0) {
        frostNow = envFrost;
    }
    const double dimNow = std::clamp(glass.readEntry("dim", 1.0), 0.0, 1.0);
    // a bevel at least 1 px wide (the shader divides by it), sharpness a share
    bevelNow = QVector4D(std::max(bevelNow.x(), 1.0f), std::max(bevelNow.y(), 0.0f), std::max(bevelNow.z(), 0.0f), std::clamp(bevelNow.w(), 0.0f, 1.0f));
    frostNow = std::clamp(frostNow, 1, 15);

    // [Light] and [DarkFrost]: the styles whose waves go beneath the frost
    const auto frostedGlass = [&glassrc](const char *name, const QVector4D &bevel, int frost, const QVector4D &underlay) {
        const KConfigGroup group = glassrc->group(QLatin1String(name));
        return FrostedGlass{QVector4D(std::max(group.readEntry("bevelWidth", double(bevel.x())), 1.0),
                                      std::max(group.readEntry("bevelRefraction", double(bevel.y())), 0.0),
                                      std::max(group.readEntry("bevelDispersion", double(bevel.z())), 0.0),
                                      std::clamp(group.readEntry("bevelSharpness", double(bevel.w())), 0.0, 1.0)),
                            std::clamp(group.readEntry("frost", frost), 1, 15),
                            QVector4D(std::max(group.readEntry("refraction", double(underlay.x())), 0.0),
                                      std::max(group.readEntry("diffraction", double(underlay.y())), 0.0),
                                      std::max(group.readEntry("etch", double(underlay.z())), 2.0),
                                      std::clamp(group.readEntry("saturation", double(underlay.w())), 0.0, 1.0))};
    };
    const FrostedGlass lightNow = frostedGlass("Light", s_lightBevel, s_lightFrost, s_lightUnderlay);
    const FrostedGlass darkFrostNow = frostedGlass("DarkFrost", s_darkFrostBevel, s_darkFrostFrost, s_darkFrostUnderlay);

    // the liquid's: it takes them at its next step
    const KConfigGroup ripple = glassrc->group(QStringLiteral("Ripple"));
    const auto number = [&ripple](const char *key, double fallback, double low, double high) {
        return std::clamp(ripple.readEntry(key, fallback), low, high);
    };
    liquid.speed = number("speed", 120, 20, 1000);
    liquid.width = number("width", 21, 2, 300);
    liquid.interval = number("interval", 1.2, 0.2, 60);
    liquid.damping = number("damping", 36, 0.2, 600);
    liquid.reflection = number("reflection", 0.3, 0, 1);
    liquid.amplitude = number("amplitude", 1, 0, 5);
    liquid.aberration = number("aberration", 3, 0, 30);
    liquid.strike = number("strike", 1, 1, 4000);
    liquid.jitter = number("jitter", 0.6, 0, 1);
    liquid.chop = number("chop", 0.3, 0, 5);
    liquid.chopScale = number("chopScale", 40, 4, 400);
    liquid.shore = number("shore", 8, 0, 60);
    liquid.shoreScale = number("shoreScale", 120, 10, 1000);
    liquid.floor = number("floor", 0.35, 0, 0.8);
    liquid.floorScale = number("floorScale", 220, 20, 2000);
    liquid.press = ripple.readEntry("stir", QStringLiteral("push")) == QLatin1String("press");
    liquid.momentum = number("momentum", 1, 0, 5);
    liquid.sloshSpeed = number("sloshSpeed", 900, 100, 4000);
    liquid.sloshDamping = number("sloshDamping", 1.5, 0.1, 60);
    liquid.click = number("click", 1, 0, 5);
    liquid.clickWidth = number("clickWidth", 24, 2, 200);

    // [Rim]: the light on the glass's rim
    const KConfigGroup rimGroup = glassrc->group(QStringLiteral("Rim"));
    RimLight rimLight;
    rimLight.followPointer = rimGroup.readEntry("followPointer", rimLight.followPointer);
    rimLight.angle = rimGroup.readEntry("angle", rimLight.angle);
    rimLight.strength = std::clamp(rimGroup.readEntry("strength", rimLight.strength), 0.0, 3.0);
    rimLight.opposite = std::clamp(rimGroup.readEntry("opposite", rimLight.opposite), 0.0, 1.0);
    rimLight.width = std::clamp(rimGroup.readEntry("width", rimLight.width), 0.5, 8.0);

    // [Power]: with less to draw, for less long
    const QString save = glassrc->group(QStringLiteral("Power")).readEntry("save", QStringLiteral("profile"));
    saving = save == QLatin1String("always") || (save == QLatin1String("battery") && (m_power.onBattery || m_power.powerSaver)) || (save == QLatin1String("profile") && m_power.powerSaver);
    if (saving) {
        rimLight.followPointer = false;
        liquid.damping = std::min(liquid.damping, s_savingDamping);
        liquid.reflection = std::min(liquid.reflection, s_savingReflection);
        liquid.sloshDamping = std::min(liquid.sloshDamping, s_savingSlosh);
        liquid.chop = 0;
    }

    // [Shape]: its outline
    const KConfigGroup shapeGroup = glassrc->group(QStringLiteral("Shape"));
    Shape shapeNow;
    shapeNow.soft = std::clamp(shapeGroup.readEntry("soft", shapeNow.soft), 0.0, 1.0);
    shapeNow.stretch = std::clamp(shapeGroup.readEntry("stretch", shapeNow.stretch), 0.0, 1.5);
    shapeNow.merge = std::clamp(shapeGroup.readEntry("merge", shapeNow.merge), 0.0, 1.0);
    const QString arriveNow = shapeGroup.readEntry("arrive", QStringLiteral("split"));
    arrive = arriveNow == QLatin1String("slide") ? Arrive::Slide : arriveNow == QLatin1String("bubble") ? Arrive::Bubble : Arrive::Split;

    // (it was true for the panel and false for KDE's until 2026-12-27)
    const QString osdNow = shapeGroup.readEntry("osd", QStringLiteral("third"));
    osd = osdNow == QLatin1String("top") ? Osd::Top
        : osdNow == QLatin1String("panel") ? Osd::Panel
        : osdNow == QLatin1String("kde") || osdNow == QLatin1String("false") ? Osd::Kde
                                                                                : Osd::Third;
    tuning.foot = std::clamp(shapeGroup.readEntry("foot", 1.0), 0.0, 2.0);
    tuning.letGo = std::clamp(shapeGroup.readEntry("letGo", 0.58), 0.4, 1.5);
    tuning.speed = std::clamp(shapeGroup.readEntry("speed", 1.0), 0.25, 3.0);

    // [Windows]: whole windows of glass
    const KConfigGroup windows = glassrc->group(QStringLiteral("Windows"));
    Sheets sheetsNow;
    if (windows.readEntry("enabled", true)) {
        sheetsNow.apps = windows.readEntry("glass", s_sheetApps);
        sheetsNow.apps.removeAll(QString());
    }
    sheetsNow.tint = std::clamp(windows.readEntry("tint", sheetsNow.tint), 0.0, 1.0);
    sheetsNow.radius = std::clamp(windows.readEntry("radius", sheetsNow.radius), 0.0, 48.0);

    if (sheetsNow != sheets || bevelNow != bevel || frostNow != frost || dimNow != dim || lightNow != m_light || darkFrostNow != m_darkFrost || rimLight != rim || shapeNow != shape) {
        sheets = sheetsNow;
        rim = rimLight;
        shape = shapeNow;
        bevel = bevelNow;
        frost = frostNow;
        dim = dimNow;
        m_light = lightNow;
        m_darkFrost = darkFrostNow;
        Q_EMIT changed();
    }
}

} // namespace KWin

#include "moc_glasssettings.cpp"
