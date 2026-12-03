#pragma once
#include <FileSystem.h>
#include <ui/pages/instance/DataPackPage.h>
#include "minecraft/MinecraftInstance.h"
#include "ui/pages/BasePage.h"
#include "ui/pages/BasePageProvider.h"
#include "ui/pages/instance/InstanceSettingsPage.h"
#include "ui/pages/instance/LogPage.h"
#include "ui/pages/instance/ManagedPackPage.h"
#include "ui/pages/instance/ModFolderPage.h"
#include "ui/pages/instance/NotesPage.h"
#include "ui/pages/instance/OtherLogsPage.h"
#include "ui/pages/instance/ResourcePackPage.h"
#include "ui/pages/instance/ScreenshotsPage.h"
#include "ui/pages/instance/ServersPage.h"
#include "ui/pages/instance/ShaderPackPage.h"
#include "ui/pages/instance/TexturePackPage.h"
#include "ui/pages/instance/VersionPage.h"
#include "ui/pages/instance/WorldListPage.h"

#ifdef BERRY_SOLO
#include "berry/BerryPublishPage.h"
#include "berry/devtools/DevToolsHost.h"
#endif

class InstancePageProvider : protected QObject, public BasePageProvider {
    Q_OBJECT
   public:
    explicit InstancePageProvider(MinecraftInstance* parent) { inst = parent; }

    virtual ~InstancePageProvider() = default;
    virtual QList<BasePage*> getPages() override
    {
        QList<BasePage*> values;

        // Every page keeps Prism's behaviour; only its navigation label is
        // replaced, because this build of the launcher is Russian and its
        // editor should read like the rest of BerryTrip, not like Prism.
        const auto add = [&values](BasePage* page, const QString& title) {
            page->setTitleOverride(title);
            values.append(page);
            return page;
        };

        add(new LogPage(inst), tr("Журнал"));
        add(new VersionPage(inst), tr("Версия"));
        add(ManagedPackPage::createPage(inst), tr("Пак сборки"));

        // .pw.toml files are packwiz metadata, not mods. They never belong in
        // the instance mods folder: the loader and Prism's own mod installer
        // both treat a stray .toml there as a broken mod. PackSync keeps them
        // in .berry/meta instead, and the filter below only accepts real mods.
        auto* modsPage = new ModFolderPage(inst, inst->loaderModList());
        modsPage->setFilter("%1 (*.zip *.jar *.litemod *.nilmod)");
        add(modsPage, tr("Моды"));

        add(new CoreModFolderPage(inst, inst->coreModList()), tr("Моды ядра"));
        add(new NilModFolderPage(inst, inst->nilModList()), tr("Моды Nil"));
        add(new ResourcePackPage(inst, inst->resourcePackList()), tr("Ресурспаки"));
        add(new GlobalDataPackPage(inst), tr("Датапаки"));
        add(new TexturePackPage(inst, inst->texturePackList()), tr("Текстуры"));
        add(new ShaderPackPage(inst, inst->shaderPackList()), tr("Шейдеры"));
        add(new NotesPage(inst), tr("Заметки"));
        add(new WorldListPage(inst, inst->worldList()), tr("Миры"));
        add(new ServersPage(inst), tr("Серверы"));
        add(new ScreenshotsPage(FS::PathCombine(inst->gameRoot(), "screenshots")), tr("Скриншоты"));
        add(new InstanceSettingsPage(inst), tr("Настройки сборки"));
        add(new OtherLogsPage("logs", tr("Other Logs"), "Other-Logs", inst), tr("Логи запусков"));

#ifdef BERRY_SOLO
        // The developer build of the launcher opens this window on a snapshot
        // (see berry::openSnapshotEditor): the publishing page belongs next to
        // the same Prism pages an author edits there. A normal player build
        // never sets the variable, so the page is not reachable from a player
        // window.
        const QString snapshotBuild = qEnvironmentVariable("BERRY_DEVTOOLS_SNAPSHOT");
        if (!snapshotBuild.isEmpty()) {
            add(new berry::BerryPublishPage(new berry::devtools::Instance(snapshotBuild)), tr("Публикация"));
        }
#endif
        return values;
    }

    virtual QString dialogTitle() override { return tr("Редактор сборки — %1").arg(inst->name()); }

   protected:
    MinecraftInstance* inst;
};
