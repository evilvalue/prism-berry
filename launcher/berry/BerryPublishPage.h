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
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "ui/pages/BasePage.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class MinecraftInstance;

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
    explicit BerryPublishPage(MinecraftInstance* instance, QWidget* parent = nullptr);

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

    /// Directory holding push.ps1 and .env, or empty when this is not a dev install.
    static QString developeDir();

   private:
    /// Publishing rewrites the pack and uploads jars to the server, so it is
    /// limited to the owner's Telegram account.
    bool m_owner = false;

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

    // --- instance backups ---------------------------------------------
    void openBackups();
    void restoreBackup(const QString& name);
    void snapshotNow();
    void updateBackupsButton();

    // --- develope/push.ps1 --------------------------------------------
    /// Runs the publish script with `scriptArgs`, streams its output into the
    /// log and reports `successText` / `failureText` (%1 = exit code) in the
    /// status line. `rescan` refreshes the file list once it succeeds.
    void runScript(const QStringList& scriptArgs, const QString& startText, const QString& successText,
                   const QString& failureText, bool rescan);
    /// -Instance <folder> so the script touches the instance this editor has
    /// open instead of whatever INSTANCE_DIR in develope/.env points at.
    QStringList instanceScriptArgs() const;
    /// Locks the page while a script runs and unlocks it afterwards.
    void setBusy(bool busy);

    /// Selection memory: the category switches and every file the author
    /// ticked or unticked are kept in develope/.publish-state.json, so the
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
    MinecraftInstance* m_instance = nullptr;
    QString m_gameRoot;
    QString m_packRoot;
    /// The folder that is published to players (PUBLISH_DIR in develope/.env).
    /// The instance the author plays in is his own: its configs stay local
    /// unless he ticks them, so the two never share one folder.
    QString m_publishRoot;
    QString m_developeDir;
    QString m_selectionPath;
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
    QPushButton* m_backups = nullptr;
    QPushButton* m_all = nullptr;
    QPushButton* m_none = nullptr;
    bool m_populating = false;
};

}  // namespace berry
