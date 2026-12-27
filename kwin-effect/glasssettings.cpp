/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glasssettings.h"

#include <KConfigGroup>
#include <KDirWatch>
#include <KSharedConfig>

#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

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

GlassSettings::GlassSettings()
    : bevel(s_liquidGlassBevel)
    , frost(s_liquidGlassFrost)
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
    KDirWatch::self()->addFile(m_glassrc);
    const auto configChanged = [this](const QString &path) {
        if (path == m_plasmarc) {
            readStyle();
        } else if (path == m_glassrc) {
            readGlass();
        }
    };
    connect(KDirWatch::self(), &KDirWatch::dirty, this, configChanged);
    connect(KDirWatch::self(), &KDirWatch::created, this, configChanged);
    connect(KDirWatch::self(), &KDirWatch::deleted, this, configChanged);
    readStyle();
    readGlass();
}

GlassSettings::~GlassSettings()
{
    KDirWatch::self()->removeFile(m_plasmarc);
    KDirWatch::self()->removeFile(m_glassrc);
}

void GlassSettings::readStyle()
{
    KSharedConfig::Ptr plasmarc = KSharedConfig::openConfig(QStringLiteral("plasmarc"), KConfig::NoGlobals);
    plasmarc->reparseConfiguration();
    const QString style = plasmarc->group(QStringLiteral("Theme")).readEntry("name", QString());
    const bool isDark = style == s_liquidGlassTheme;
    const FrostedGlass *isFrosted = style == s_liquidGlassLightTheme ? &m_light : style == s_liquidGlassDarkFrostTheme ? &m_darkFrost : nullptr;
    if (isDark != dark || isFrosted != frosted) {
        dark = isDark;
        frosted = isFrosted;
        Q_EMIT changed();
    }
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

    // [Shape]: its outline
    const KConfigGroup shapeGroup = glassrc->group(QStringLiteral("Shape"));
    Shape shapeNow;
    shapeNow.soft = std::clamp(shapeGroup.readEntry("soft", shapeNow.soft), 0.0, 1.0);
    shapeNow.stretch = std::clamp(shapeGroup.readEntry("stretch", shapeNow.stretch), 0.0, 1.5);
    shapeNow.merge = std::clamp(shapeGroup.readEntry("merge", shapeNow.merge), 0.0, 1.0);
    const QString arriveNow = shapeGroup.readEntry("arrive", QStringLiteral("split"));
    arrive = arriveNow == QLatin1String("slide") ? Arrive::Slide : arriveNow == QLatin1String("bubble") ? Arrive::Bubble : Arrive::Split;

    if (bevelNow != bevel || frostNow != frost || lightNow != m_light || darkFrostNow != m_darkFrost || rimLight != rim || shapeNow != shape) {
        rim = rimLight;
        shape = shapeNow;
        bevel = bevelNow;
        frost = frostNow;
        m_light = lightNow;
        m_darkFrost = darkFrostNow;
        Q_EMIT changed();
    }
}

} // namespace KWin

#include "moc_glasssettings.cpp"
