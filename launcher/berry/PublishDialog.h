// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

#include <QDialog>
#include <QHash>
#include <QString>
#include <QVector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
class MinecraftInstance;

namespace berry {

/// Review window shown before a developer publishes the instance.
///
/// It lists everything the pack can ship, grouped like Prism's instance editor,
/// and separates mods that the launcher downloads (Modrinth / CurseForge) from
/// local jars. The selection is written to a small JSON file and consumed by
/// develope/push.py, so the published pack matches exactly what was ticked.
class PublishDialog : public QDialog {
    Q_OBJECT

   public:
    PublishDialog(MinecraftInstance* instance, const QString& developeDir, const QString& packRoot,
                  QWidget* parent = nullptr);

    /// Absolute path to the selection file; empty until the dialog is accepted.
    QString selectionPath() const { return m_selectionPath; }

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
    };

    void buildUi();
    QWidget* buildFilesPage();
    QWidget* buildPreviewPage();
    void buildPreview();
    void scan();
    void scanMods();
    void scanResources();
    void scanConfigs();
    void scanEmotes();
    void scanClientFiles();
    void addItem(Item item);
    void populate();
    void refreshSummary();
    bool writeSelection();

    int currentCategory() const;
    bool matchesFilter(const Item& item) const;
    void setCategorySelected(bool selected);
    void showDetails(QTreeWidgetItem* row);

    QString m_gameRoot;
    QString m_packRoot;
    QString m_developeDir;
    QString m_selectionPath;
    QVector<Item> m_items;

    QListWidget* m_side = nullptr;
    QTabWidget* m_tabs = nullptr;
    QTreeWidget* m_tree = nullptr;
    QTreeWidget* m_preview = nullptr;
    QLabel* m_previewSummary = nullptr;
    QLabel* m_previewHint = nullptr;
    QLineEdit* m_search = nullptr;
    QLabel* m_count = nullptr;
    QLabel* m_hint = nullptr;
    QLabel* m_details = nullptr;
    QCheckBox* m_confirm = nullptr;
    QPushButton* m_publish = nullptr;
    QPushButton* m_all = nullptr;
    QPushButton* m_none = nullptr;
    bool m_populating = false;
};

}  // namespace berry
