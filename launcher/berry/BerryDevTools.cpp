// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryDevTools.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>

namespace berry {

QString findDevToolsDir(const QString& dataRoot, const QString& exeDir, const QString& overrideDir)
{
    QStringList candidates;
    if (!overrideDir.isEmpty())
        candidates << overrideDir;

    QStringList bases;
    if (!dataRoot.isEmpty())
        bases << dataRoot;
    if (!exeDir.isEmpty()) {
        const QDir exe(exeDir);
        bases << exeDir << exe.absoluteFilePath(QStringLiteral(".."))
              << exe.absoluteFilePath(QStringLiteral("../..")) << exe.absoluteFilePath(QStringLiteral("../../.."));
    }

    // "devtools" is the folder install.ps1 creates; "berry-devtools" is the
    // checkout the developer works in. "develope" is the legacy name: older
    // installs used it, and they keep publishing until they are moved over.
    const QStringList names{ QStringLiteral("devtools"), QStringLiteral("berry-devtools"), QStringLiteral("develope") };

    for (const QString& base : bases) {
        for (const QString& name : names)
            candidates << QDir(base).filePath(name);
    }

    for (const QString& dir : candidates) {
        if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("push.ps1"))))
            return dir;
    }
    return QString();
}

QString devToolsOverrideDir()
{
    const QString current = qEnvironmentVariable("BERRY_DEVTOOLS_DIR");
    if (!current.isEmpty())
        return current;
    return qEnvironmentVariable("BERRY_DEVELOPE_DIR");
}

}  // namespace berry
