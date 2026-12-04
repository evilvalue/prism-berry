// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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

#include "ResourceFolderLoadTask.h"

#include "Application.h"
#include "FileSystem.h"
#include "minecraft/mod/MetadataHandler.h"

#include <QThread>
#include <utility>

ResourceFolderLoadTask::ResourceFolderLoadTask(const QDir& resourceDir,
                                               const QDir& indexDir,
                                               bool isIndexed,
                                               bool cleanOrphan,
                                               std::function<Resource*(const QFileInfo&)> createFunction)
    : Task(false)
    , m_resource_dir(resourceDir)
    , m_index_dir(indexDir)
    , m_is_indexed(isIndexed)
    , m_clean_orphan(cleanOrphan)
    , m_create_func(std::move(createFunction))
    , m_result(new Result())
    , m_mainThread(thread())
{}

void ResourceFolderLoadTask::executeTask()
{
    if (thread() != m_mainThread) {
        connect(this, &Task::finished, this->thread(), &QThread::quit);
    }

    if (m_is_indexed) {
        // Read metadata first: Prism's own index, then the packwiz metafiles
        // that a pack keeps next to the jars.
        getFromMetadata();
        getFromResourceMetadata();
    }

    // Read JAR files that don't have metadata
    m_resource_dir.refresh();
    for (auto entry : m_resource_dir.entryInfoList()) {
        // packwiz keeps a metafile next to every jar it manages, and a pack
        // shipped with those files leaves them in mods/. A ".pw.toml" is
        // metadata, not a mod: the resource it describes is built from the
        // index above, and listing the metafile itself put rows named
        // "jei-1.21.1.pw.toml" with the version "File" into the mods page.
        if (entry.fileName().endsWith(QLatin1String(".pw.toml"), Qt::CaseInsensitive))
            continue;

        auto filePath = entry.absoluteFilePath();
        if (auto* app = APPLICATION_DYN; (app != nullptr) && app->checkQSavePath(filePath)) {
            continue;
        }
        auto newFilePath = FS::getUniqueResourceName(filePath);
        if (newFilePath != filePath) {
            FS::move(filePath, newFilePath);
            entry = QFileInfo(newFilePath);
        }

        Resource* resource = m_create_func(entry);
        resource->moveToThread(m_mainThread);

        if (resource->enabled()) {
            if (m_result->resources.contains(resource->internalId())) {
                m_result->resources[resource->internalId()]->setStatus(ResourceStatus::Installed);
                // Delete the object we just created, since a valid one is already in the mods list.
                delete resource;
            } else {
                m_result->resources[resource->internalId()].reset(resource);
                m_result->resources[resource->internalId()]->setStatus(ResourceStatus::NoMetadata);
            }
        } else {
            QString choppedId = resource->internalId().chopped(9);
            if (m_result->resources.contains(choppedId)) {
                m_result->resources[resource->internalId()].reset(resource);

                auto metadata = m_result->resources[choppedId]->metadata();
                if (metadata) {
                    resource->setMetadata(*metadata);

                    m_result->resources[resource->internalId()]->setStatus(ResourceStatus::Installed);
                    m_result->resources.remove(choppedId);
                }
            } else {
                m_result->resources[resource->internalId()].reset(resource);
                m_result->resources[resource->internalId()]->setStatus(ResourceStatus::NoMetadata);
            }
        }
    }

    // Remove orphan metadata to prevent issues
    // See https://github.com/PolyMC/PolyMC/issues/996
    if (m_clean_orphan) {
        QMutableMapIterator iter(m_result->resources);
        while (iter.hasNext()) {
            auto resource = iter.next().value();
            if (resource->status() == ResourceStatus::NotInstalled && !m_packwiz_ids.contains(resource->internalId())) {
                resource->destroy(m_index_dir, false, false);
                iter.remove();
            }
        }
    }

    if (m_aborted) {
        emit finished();
    } else {
        emitSucceeded();
    }
}

/// The pack's own layout: `mods/<name>.pw.toml` describes `mods/<filename>`, and
/// the jar itself only exists on the client that synced the pack. Reading these
/// metafiles is what makes the editor's mods page list the pack's mods instead
/// of listing the metafiles as if they were mods.
void ResourceFolderLoadTask::getFromResourceMetadata()
{
    m_resource_dir.refresh();
    for (const auto& entry : m_resource_dir.entryList({ QStringLiteral("*.pw.toml") }, QDir::Files)) {
        auto metadata = Metadata::get(m_resource_dir, entry);
        if (!metadata.isValid() || metadata.filename.isEmpty())
            continue;

        auto* resource = m_create_func(QFileInfo(m_resource_dir.filePath(metadata.filename)));
        resource->moveToThread(m_mainThread);
        resource->setMetadata(metadata);
        resource->setStatus(ResourceStatus::NotInstalled);

        m_packwiz_ids.insert(resource->internalId());
        // The jar scan below turns this entry into "installed" when the file is
        // there, keeping the metadata it just read.
        m_result->resources[resource->internalId()].reset(resource);
    }
}

void ResourceFolderLoadTask::getFromMetadata()
{
    m_index_dir.refresh();
    for (const auto& entry : m_index_dir.entryList(QDir::Files)) {
        if (!entry.endsWith(".pw.toml")) {
            continue;
        }

        auto metadata = Metadata::get(m_index_dir, entry);

        if (!metadata.isValid()) {
            continue;
        }

        auto* resource = m_create_func(QFileInfo(m_resource_dir.filePath(metadata.filename)));
        resource->moveToThread(m_mainThread);
        resource->setMetadata(metadata);
        resource->setStatus(ResourceStatus::NotInstalled);
        m_result->resources[resource->internalId()].reset(resource);
    }
}
