// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

/// Prism's own startup: command line, Application, resources and event loop.
///
/// It lives in this library instead of main.cpp because two programs are built
/// from these sources: the launcher and the developer module's editor. The
/// editor prepares its snapshot instance, rewrites the arguments to
/// `--dir <editor data> --show berry-snapshot` and calls this, so both windows
/// are the same Prism code and not a second implementation.
int prismLauncherMain(int argc, char* argv[]);
