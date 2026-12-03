// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/BerryDevToolsPages.h"

namespace berry {

namespace {

DevToolsPageFactory& factory()
{
    static DevToolsPageFactory instance;
    return instance;
}

}  // namespace

void setDevToolsPageFactory(DevToolsPageFactory newFactory)
{
    factory() = std::move(newFactory);
}

BasePage* makeDevToolsPage(MinecraftInstance* instance)
{
    const auto& make = factory();
    return make ? make(instance) : nullptr;
}

namespace {

QString& pendingSnapshot()
{
    static QString snapshot;
    return snapshot;
}

}  // namespace

void requestEditorSnapshot(const QString& snapshot)
{
    pendingSnapshot() = snapshot;
}

QString takeEditorSnapshot()
{
    const QString snapshot = pendingSnapshot();
    pendingSnapshot().clear();
    return snapshot;
}

}  // namespace berry
