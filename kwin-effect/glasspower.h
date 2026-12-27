/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// Whether the computer is on battery and which power profile it's in (plasma-glass): UPower's, followed live
#pragma once

#include <QObject>
#include <QVariantMap>

namespace KWin
{

class GlassPower : public QObject
{
    Q_OBJECT

public:
    GlassPower();

    bool onBattery = false;
    bool powerSaver = false; // the power-saver profile

Q_SIGNALS:
    void changed();

private Q_SLOTS:
    void propertiesChanged(const QString &interface, const QVariantMap &properties);

private:
    void ask(const QString &service, const QString &path, const QString &interface, const QString &property);
    void take(const QString &property, const QVariant &value);
};

} // namespace KWin
