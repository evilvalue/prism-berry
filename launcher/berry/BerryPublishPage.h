// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QColor>
#include <QHash>
#include <QJsonObject>

#include <functional>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "ui/pages/BasePage.h"

namespace berry {
namespace devtools {
class Instance;
}
}  // namespace berry

class QDialog;
class QCheckBox;
class QComboBox;
class QNetworkAccessManager;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace berry {

/// Publishing page of the instance editor.
///
/// Edit Instance already has the real Prism pages (version, modpack, mods,
/// resource packs, shader packs, worlds, servers, settings, logs). This page
/// sits next to them and answers a different question: what leaves this
/// instance when the pack is published, where it goes and what players lose.
class BerryPublishPage : public QWidget, public BasePage {
    Q_OBJECT

   public:
    explicit BerryPublishPage(devtools::Instance* instance, QWidget* parent = nullptr);

    QString id() const override { return QStringLiteral("berry_publish"); }
    QString displayName() const override { return tr("Публикация"); }
    QIcon icon() const override;
    QString helpPage() const override { return QString(); }
    /// false keeps Edit Instance open while push.py is still running.
    bool apply() override;
    void openedImpl() override;
    bool shouldDisplay() const override;

    /// Development hook: renders the change preview instead of the file list.
    void showPreviewTab();

    /// Selects one of the tabs by index: used by the module's --shot run to
    /// capture every area of the editor without a mouse.
    void showTab(int index);

    /// Saves the backups dialog to `path` instead of opening it, then returns.
    /// The module's review run uses it to prove the snapshot list renders.
    void captureBackups(const QString& path);

    /// Directory of the separately installed developer module (push.ps1 and
    /// .env), or empty when it is not installed.
    static QString devToolsDir();

    /// The actions the module window's menu and keyboard bind to. They are the
    /// same slots the buttons run, so a click and a combination never do two
    /// different things.
    void refreshAll();
    void focusSearch();
    void showBackups();
    /// Build snapshots: what players and the server receive, each side
    /// separately, with create/copy/push/delete.
    void showSnapshots();
    /// Adds a mod/resource/shader pack to the build that is being edited
    /// (the live pack or the selected snapshot).
    void addToBuild();
    /// Folder the editor edits right now: the selected snapshot's build, or
    /// the live pack when no snapshot is selected.
    QString buildRoot() const;
    /// Selected snapshot name, empty for the live pack.
    QString workingBuild() const { return m_build; }
    void showConsole();
    void publishAll();
    void publishServer();
    void publishClient();
    /// Stops a running push.ps1 instead of waiting for a stuck SFTP upload.
    void stopRunning();
    /// Space on the file list: ticks the current row the way a click does.
    void toggleCurrentRow();
    bool isBusy() const { return m_publishing; }
    /// Version from the pack's pack.toml, for the window header.
    QString packVersion() const;
    /// Esc in the editor: clears the search when it has text, otherwise the
    /// window closes. Returns true when the key was used here.
    bool escape();
    QStringList tabTitles() const;
    QString instanceRoot() const { return m_gameRoot; }
    QString moduleDir() const { return m_devToolsDir; }

    /// Self-test hooks (module's --self-test). With the mode on, publishing,
    /// uploading, stopping a process, opening dialogs and opening folders are
    /// recorded by id instead of carried out: the point is to prove the key or
    /// menu item reached its handler, not to do the work twice.
    void setSelfTest(bool on);
    QStringList selfTestLog() const { return m_selfTestLog; }
    /// Focuses the file list, where Space is bound.
    void focusFileList();
    void setSearchText(const QString& text);
    QString searchText() const;
    /// Opens a folder or file, or records the request in self-test mode.
    void openPath(const QString& path);

    /// Package folder the editor writes to (PACKWIZ_DIR from the module's .env).
    QString packRoot() const { return m_packRoot; }

    /// Verification hook (`--ops`): runs one build operation through the same
    /// functions the dialogs call, without any dialog. Returns an empty string
    /// on success, otherwise what went wrong. Specs: `add-file|folder|path`,
    /// `download|folder|url`, `modrinth|slug`, `remove|relPath`,
    /// `select|snapshot`, `active|snapshot`, `copy|snapshot[|newName]`,
    /// `publish|snapshot|side`, `delete|snapshot`, `work|snapshot`.
    QString reviewOperation(const QString& spec);
    /// Output of the last script run (packwiz/git/SFTP), for the review log.
    QString scriptLog() const;

   signals:
    /// Emitted when a script starts and ends, so the window can disable the
    /// actions that would start a second one.
    void busyChanged(bool busy);

   private:
    enum Category {
        All = 0,
        Mods,
        ResourcePacks,
        Shaders,
        Configs,
        Emotes,
        ClientFiles,
    };

    struct Item {
        /// What publishing does with the file, compared against the pack.
        enum class Change {
            Same,
            Add,
            Update,
            Remove,
        };

        Category category = Mods;
        QString name;
        QString relPath;
        QString source;
        QString meta;
        qint64 size = 0;
        bool selected = true;
        bool autoDownload = false;
        bool local = false;
        bool locked = false;
        Change change = Change::Same;
        QString where;
        /// Packwiz "side": both / client / server. Drives the "Куда" column and
        /// the folder grouping, so a server-only mod is never mistaken for a
        /// client download.
        QString side = QStringLiteral("both");
    };

    // --- what leaves the instance -------------------------------------
    void buildUi();
    QWidget* buildFilesPage();
    QWidget* buildClientsPage();
    QWidget* buildPreviewPage();
    QWidget* buildReleasesPage();
    QWidget* buildServerPage();

    // --- published builds (server and client kept apart) ----------------
    /// Fills the «Публикации» tab from publish-history.json: one list of what
    /// went to the server and one of what players update from, plus the build
    /// that is live right now.
    void refreshReleases();
    /// Pushes one side only: "server" uploads the pack's jars over SFTP,
    /// "client" rewrites the pack and commits it, leaving the other side alone.
    void pushSide(const QString& side);

    // --- optional client mods and managed options ----------------------
    /// Reads berry-clients.json from the pack into the editor tables.
    void loadClients();
    /// Writes the tables back to berry-clients.json with a new revision, which
    /// is what makes the forced options reach players on their next update.
    void saveClients();
    void addClientMod();
    void removeClientMod();
    void addClientOption();
    void removeClientOption();
    void scan();
    void scanMods();
    void scanResources();
    void scanConfigs();
    void scanEmotes();
    void scanClientFiles();
    void addItem(Item item);
    void populate();
    void buildPreview();
    void refreshSummary();
    bool anyModSelected() const;
    bool writeSelection();
    void publish();

    // --- build snapshots (the published pack, not the instance) --------
    void openSnapshots();
    /// Removes one snapshot and keeps the module consistent with its absence:
    /// the players' mark moves to the newest remaining build, and a window that
    /// was editing the deleted build reopens on that one — the same path as
    /// «Работать с этим» — or closes when nothing is left. `interactive` asks
    /// before refusing and warns; the review operation passes false.
    bool deleteSnapshot(const QString& name, bool interactive);
    /// Reopens the whole window on another snapshot (the «Работать с этим»
    /// path): the mods page follows the junction, so the window has to move.
    void workOnSnapshot(const QString& name);
    /// Writes active.json the way push.py does, so the mark is already on disk
    /// when the window closes.
    bool writeActiveSnapshot(const QString& name) const;
    void snapshotBuildNow();
    void pushSnapshot(const QString& name, const QString& side);
    void copySnapshot(const QString& name);
    void setActiveSnapshot(const QString& name);
    QString snapshotsDir() const;
    void updateSnapshotsButton();
    /// Name of the snapshot players and the server are on, from
    /// snapshots/active.json (written by push.py).
    QString activeSnapshot() const;

    // --- editing one build (live pack or a snapshot) -------------------
    /// Fills the build picker and restores the selected build.
    void refreshBuilds();
    /// Switches the editor to another build and rereads everything.
    void selectBuild(const QString& name);
    void updateBuildBar();
    /// Copies a file into `<build>/<folder>/`, asking before a replacement.
    bool addFileToBuild(const QString& path, const QString& folder, QString* error = nullptr);
    /// Downloads `url` into `<build>/<folder>/` and rescans when done.
    void downloadIntoBuild(const QString& url, const QString& folder,
                           std::function<void(bool, const QString&)> done = {});
    /// `packwiz modrinth add` inside the selected build (refresh first).
    void installFromModrinth(const QString& slug, std::function<void(bool, const QString&)> done = {});
    void appendInstallLog(const QByteArray& output);
    /// Deletes one file (and the jar of its metafile) from the selected build.
    void removeFromBuild(int index);
    bool removeFromBuild(const QString& relPath, bool confirm);

    // --- instance backups ---------------------------------------------
    void openBackups();
    void restoreBackup(const QString& name);
    void snapshotNow();
    void updateBackupsButton();

    // --- push.ps1 модуля разработчика ---------------------------------
    /// Runs the publish script with `scriptArgs`, streams its output into the
    /// log and reports `successText` / `failureText` (%1 = exit code) in the
    /// status line. `rescan` refreshes the file list once it succeeds.
    void runScript(const QStringList& scriptArgs, const QString& startText, const QString& successText,
                   const QString& failureText, bool rescan);
    /// -Instance <folder> so the script touches the instance this editor has
    /// open instead of whatever INSTANCE_DIR in the module's .env points at.
    QStringList instanceScriptArgs() const;
    /// Locks the page while a script runs and unlocks it afterwards.
    void setBusy(bool busy);

    /// Selection memory: the category switches and every file the author
    /// ticked or unticked are kept in the module's .publish-state.json, so the
    /// same "what leaves this instance" survives restarts like mod toggles do.
    static QString stateKey(Category category);
    QString statePath() const;
    QString backupsDir() const;
    void loadState();
    bool saveState();
    bool categoryEnabled(Category category) const;
    bool defaultSelected(const Item& item) const;
    void applyState();
    void setCategoryEnabled(Category category, bool enabled);
    void appendLog(const QString& text);
    void setStatus(const QString& text, const QColor& color);
    bool matchesFilter(const Item& item) const;
    Category currentCategory() const;
    void setCategorySelected(bool selected);
    void showDetails(QTreeWidgetItem* row);
    /// Folder heading a file is grouped under: "mods/", "config/<sub>/", ...
    QString groupKey(const Item& item) const;
    /// Selects or clears every file under a group row.
    void setGroupSelected(QTreeWidgetItem* group, bool selected);

    /// The instance being published from. Needed only to refuse a publish
    /// while the game has the pack files open.
    devtools::Instance* m_instance = nullptr;
    QString m_gameRoot;
    QString m_packRoot;
    /// The folder that is published to players (PUBLISH_DIR in the module's .env).
    /// The instance the author plays in is his own: its configs stay local
    /// unless he ticks them, so the two never share one folder.
    QString m_publishRoot;
    QString m_devToolsDir;
    QString m_selectionPath;
    /// Snapshot being edited; empty means the live pack (PACKWIZ_DIR).
    QString m_build;
    QVector<Item> m_items;
    QHash<int, bool> m_categoryEnabled;
    QHash<QString, bool> m_overrides;
    /// Folders the author expanded or collapsed, and the view he left behind.
    /// Both survive a restart, like the ticks themselves.
    QHash<QString, bool> m_expandedFolded;
    int m_savedCategory = -1;
    int m_savedTab = 0;
    QHash<int, QCheckBox*> m_categoryChecks;
    bool m_publishing = false;

    QComboBox* m_category = nullptr;
    QCheckBox* m_personal = nullptr;
    QTabWidget* m_tabs = nullptr;
    QTreeWidget* m_tree = nullptr;
    QTreeWidget* m_preview = nullptr;
    QLineEdit* m_search = nullptr;
    QLabel* m_context = nullptr;
    QLabel* m_count = nullptr;
    QLabel* m_hint = nullptr;
    QLabel* m_details = nullptr;
    QLabel* m_previewSummary = nullptr;
    QLabel* m_previewHint = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_clientStatus = nullptr;
    QTreeWidget* m_clientMods = nullptr;
    QTreeWidget* m_clientOptions = nullptr;
    QComboBox* m_clientModPick = nullptr;
    QCheckBox* m_packsDefault = nullptr;
    QCheckBox* m_shadersDefault = nullptr;
    QPlainTextEdit* m_log = nullptr;
    QCheckBox* m_confirm = nullptr;
    QPushButton* m_publish = nullptr;
    /// Appears next to «Опубликовать» only while a script runs: a publish that
    /// hangs on SFTP must be stoppable without killing the editor.
    QPushButton* m_stop = nullptr;
    QProcess* m_process = nullptr;
    bool m_stopped = false;
    bool m_selfTestMode = false;
    QStringList m_selfTestLog;
    /// Exit code of the last push.ps1 run; -1 while it has not finished.
    int m_lastScriptExit = -1;
    void record(const QString& id);
    QPushButton* m_backups = nullptr;
    QPushButton* m_snapshots = nullptr;
    QComboBox* m_buildPick = nullptr;
    QLabel* m_buildNote = nullptr;
    QPushButton* m_addToBuild = nullptr;
    bool m_buildsLoading = false;
    QProcess* m_install = nullptr;
    QNetworkAccessManager* m_net = nullptr;
    QPushButton* m_all = nullptr;
    QPushButton* m_none = nullptr;
    QLabel* m_serverStatus = nullptr;
    QLabel* m_releaseCurrent = nullptr;
    QLabel* m_releaseStatus = nullptr;
    QTreeWidget* m_releaseServer = nullptr;
    QTreeWidget* m_releaseClient = nullptr;
    QPushButton* m_releaseHistory = nullptr;
    QPushButton* m_pushServer = nullptr;
    QPushButton* m_pushClient = nullptr;
    QString m_shotFile;
    bool m_populating = false;
    /// True after scan() walked the build: the selection then describes every
    /// managed file, so an unticked one may be removed from the pack.
    bool m_scanComplete = false;
};

}  // namespace berry
