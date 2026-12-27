/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glasspower.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>

namespace KWin
{

static const QString s_upower = QStringLiteral("org.freedesktop.UPower");
static const QString s_upowerPath = QStringLiteral("/org/freedesktop/UPower");
static const QString s_profiles = QStringLiteral("org.freedesktop.UPower.PowerProfiles"); // (power-profiles-daemon, or tuned's)
static const QString s_profilesPath = QStringLiteral("/org/freedesktop/UPower/PowerProfiles");
static const QString s_onBattery = QStringLiteral("OnBattery");
static const QString s_activeProfile = QStringLiteral("ActiveProfile");

GlassPower::GlassPower()
{
    // (nothing here waits for an answer: where there's no such service, it's never saving)
    ask(s_upower, s_upowerPath, s_upower, s_onBattery);
    ask(s_profiles, s_profilesPath, s_profiles, s_activeProfile);
}

void GlassPower::ask(const QString &service, const QString &path, const QString &interface, const QString &property)
{
    QDBusConnection bus = QDBusConnection::systemBus();
    const QString properties = QStringLiteral("org.freedesktop.DBus.Properties");
    bus.connect(service, path, properties, QStringLiteral("PropertiesChanged"), this, SLOT(propertiesChanged(QString, QVariantMap)));
    QDBusMessage get = QDBusMessage::createMethodCall(service, path, properties, QStringLiteral("Get"));
    get << interface << property;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(get), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, property](QDBusPendingCallWatcher *watcher) {
        const QDBusPendingReply<QDBusVariant> reply = *watcher;
        watcher->deleteLater();
        if (reply.isValid()) {
            take(property, reply.value().variant());
        }
    });
}

void GlassPower::propertiesChanged(const QString &, const QVariantMap &properties)
{
    for (const QString &property : {s_onBattery, s_activeProfile}) {
        if (const auto it = properties.constFind(property); it != properties.constEnd()) {
            take(property, *it);
        }
    }
}

void GlassPower::take(const QString &property, const QVariant &value)
{
    bool &is = property == s_onBattery ? onBattery : powerSaver;
    const bool now = property == s_onBattery ? value.toBool() : value.toString() == QLatin1String("power-saver");
    if (is != now) {
        is = now;
        Q_EMIT changed();
    }
}

} // namespace KWin

#include "moc_glasspower.cpp"
