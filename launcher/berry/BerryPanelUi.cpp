// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryPanelUi.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace berry {

inline namespace panelui {

int totalRamGb()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
        return static_cast<int>(status.ullTotalPhys / (1024ull * 1024ull * 1024ull));
#endif
    return 8;
}

}  // namespace panelui

}  // namespace berry
