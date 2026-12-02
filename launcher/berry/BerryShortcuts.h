// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#pragma once

// Keys the launcher and the developer module both use.
//
// The launcher's panel and the module's editor are one product: a person who
// closes a page with Esc in the launcher must not find that Esc does nothing
// there, and F5/Find/Ctrl+K mean the same thing in both windows. Every shared
// combination is written once here and read from here, so the two windows
// cannot drift apart when one of them is changed.
//
// ids exist because the module proves its bindings by running them: the
// self-test walks this table, sends each combination, and checks that the
// handler with the same id actually ran. The help dialog prints this same
// table, so it can never describe a key that is not bound.

#include <QKeySequence>
#include <QPair>
#include <QString>
#include <QVector>

namespace berry::shortcuts {

/// Leave the page / close what is on top. The launcher's panel already binds
/// this to Esc; the editor uses the same key for dialogs and the window.
inline QKeySequence back()
{
    return QKeySequence(Qt::Key_Escape);
}

/// Reread what is on screen. F5 in the launcher's pages, F5 in the editor.
inline QKeySequence refresh()
{
    return QKeySequence(Qt::Key_F5);
}

/// Ctrl+F, the platform's own Find key.
inline QKeySequence find()
{
    return QKeySequence::Find;
}

/// The one action a screen is for. Prism's dialogs accept on Ctrl+Enter, so
/// publishing keeps the same combination.
inline QKeySequence primary()
{
    return QKeySequence(QStringLiteral("Ctrl+Return"));
}

/// Stop the running game in the launcher, stop the running script here.
inline QKeySequence stop()
{
    return QKeySequence(QStringLiteral("Ctrl+K"));
}

/// Instance backups, next to the publish button in the editor.
inline QKeySequence backups()
{
    return QKeySequence(QStringLiteral("Ctrl+B"));
}

/// The packwiz console: a terminal key, not a letter.
inline QKeySequence console()
{
    return QKeySequence(QStringLiteral("Ctrl+`"));
}

/// Quit the whole program, as everywhere else on the platform. Windows has no
/// standard Quit key at all (QKeySequence::Quit is empty there), so the editor
/// would show a blank row in its help and bind nothing: Ctrl+Q is the fallback.
inline QKeySequence quit()
{
    const QKeySequence standard = QKeySequence::Quit;
    return standard.isEmpty() ? QKeySequence(QStringLiteral("Ctrl+Q")) : standard;
}

/// Help. F1 opens the list of combinations described by this file.
inline QKeySequence help()
{
    return QKeySequence(Qt::Key_F1);
}

/// Opening the module's editor from the launcher's settings card.
///
/// This one belongs to the launcher, not to the editor: the editor window *is*
/// the editor and has no such action. It stays out of `bindings()` for exactly
/// that reason — the module's self-test proves the table it binds — but the key
/// still lives here, so the card's tooltip and the real binding cannot disagree.
inline QKeySequence devTools()
{
    return QKeySequence(QStringLiteral("Ctrl+E"));
}

/// Ctrl+1 … Ctrl+9 for the first nine pages/tabs, like Prism's instance list.
inline QKeySequence tab(int index)
{
    if (index < 1 || index > 9)
        return QKeySequence();
    return QKeySequence(QStringLiteral("Ctrl+%1").arg(index));
}

/// One registered combination: the id the self-test looks for in the handler
/// log, the key itself and the sentence the help dialog shows.
struct Binding {
    QString id;
    QKeySequence keys;
    QString what;
};

/// Every combination the editor binds, in the order its help lists them.
/// Ctrl+Tab is not here on purpose: QTabWidget handles it itself, so there is
/// no handler of ours to prove.
inline QVector<Binding> bindings()
{
    return {
        { QStringLiteral("refresh"), refresh(), QStringLiteral("Обновить список, предпросмотр и публикации") },
        { QStringLiteral("find"), find(), QStringLiteral("Поиск по файлам сборки") },
        { QStringLiteral("publish"), primary(), QStringLiteral("Опубликовать сборку целиком") },
        { QStringLiteral("backups"), backups(), QStringLiteral("Бекапы инстанса") },
        { QStringLiteral("console"), console(), QStringLiteral("Консоль packwiz") },
        { QStringLiteral("stop"), stop(), QStringLiteral("Остановить публикацию или заливку") },
        { QStringLiteral("space"), QKeySequence(Qt::Key_Space), QStringLiteral("Отметить или снять текущий файл") },
        { QStringLiteral("tab1"), tab(1), QStringLiteral("Вкладка 1 — файлы") },
        { QStringLiteral("tab2"), tab(2), QStringLiteral("Вкладка 2 — клиентские") },
        { QStringLiteral("tab3"), tab(3), QStringLiteral("Вкладка 3 — предпросмотр") },
        { QStringLiteral("tab4"), tab(4), QStringLiteral("Вкладка 4 — публикации") },
        { QStringLiteral("tab5"), tab(5), QStringLiteral("Вкладка 5 — сервер") },
        { QStringLiteral("escape"), back(), QStringLiteral("Снять поиск, затем закрыть окно") },
        { QStringLiteral("quit"), quit(), QStringLiteral("Выход") },
        { QStringLiteral("help"), help(), QStringLiteral("Эта справка") },
    };
}

/// Key of one binding by id; an empty sequence when the id is unknown.
inline QKeySequence key(const QString& id)
{
    for (const Binding& binding : bindings()) {
        if (binding.id == id)
            return binding.keys;
    }
    return QKeySequence();
}

/// Human-readable rows for the help dialog: keys and what they do.
inline QVector<QPair<QString, QString>> table()
{
    QVector<QPair<QString, QString>> rows;
    for (const Binding& binding : bindings())
        rows.append({ binding.keys.toString(QKeySequence::NativeText), binding.what });
    return rows;
}

}  // namespace berry::shortcuts
