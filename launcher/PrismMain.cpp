// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "PrismMain.h"

#include <QCoreApplication>
#include <QDir>
#include <QPixmapCache>
#include <QTranslator>
#include <vector>

#include "Application.h"

#ifdef BERRY_SOLO
#include "berry/BerryTheme.h"
#endif

#if defined Q_OS_WIN32
#include "console/WindowsConsole.h"
#endif

int prismLauncherMain(int argc, char* argv[])
{
#if defined Q_OS_WIN32
    // used on Windows to attach the standard IO streams
    console::WindowsConsoleGuard _consoleGuard;
#endif

    QPixmapCache::setCacheLimit(1024 * 20);

#ifdef BERRY_SOLO
    // Fusion must be in place before any widget exists. Switching the style at
    // runtime (as the theme used to do) makes Qt 6.8 wrap styles in a
    // QStyleSheetStyle chain whose polish() crashes while Prism reparents the
    // mod download dialog's filter widget, closing the launcher.
    std::vector<char*> berryArgv(argv, argv + argc);
    berryArgv.push_back(const_cast<char*>("-style"));
    berryArgv.push_back(const_cast<char*>("fusion"));
    berryArgv.push_back(nullptr);
    argc += 2;
    argv = berryArgv.data();
#endif

    // initialize Qt
    Application app(argc, argv);

#ifdef BERRY_SOLO
    // One look for the whole process: the panel, the instance editor and every
    // dialog it opens (catalogs, confirmations, progress) use BerryTrip's dark
    // palette, accent and typeface instead of whatever the platform style
    // draws on its own.
    berry::theme::applyApplication();

    // Qt's own strings — "Cancel", "Help", "Close", the file dialog — come
    // from qtbase_ru.qm; the rest of the window is Russian and those buttons
    // stayed English without it.
    auto* qtTranslations = new QTranslator(&app);
    if (qtTranslations->load(QStringLiteral("qtbase_ru.qm"), QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("translations"))))
        QCoreApplication::installTranslator(qtTranslations);
#endif

    switch (app.status()) {
        case Application::StartingUp:
        case Application::Initialized: {
            Q_INIT_RESOURCE(multimc);
            Q_INIT_RESOURCE(backgrounds);
            Q_INIT_RESOURCE(documents);
#ifdef BERRY_SOLO
            Q_INIT_RESOURCE(berrytrip);
            Q_INIT_RESOURCE(berry);
#else
            Q_INIT_RESOURCE(prismlauncher);
#endif

            Q_INIT_RESOURCE(pe_dark);
            Q_INIT_RESOURCE(pe_light);
            Q_INIT_RESOURCE(pe_blue);
            Q_INIT_RESOURCE(pe_colored);
            Q_INIT_RESOURCE(breeze_dark);
            Q_INIT_RESOURCE(breeze_light);
            Q_INIT_RESOURCE(flat);
            Q_INIT_RESOURCE(flat_white);

            Q_INIT_RESOURCE(shaders);
            return app.exec();
        }
        case Application::Failed:
            return 1;
        case Application::Succeeded:
            return 0;
        default:
            return -1;
    }
}
