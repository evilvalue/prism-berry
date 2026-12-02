// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "berry/devtools/DevToolsSelfTest.h"

#include "berry/BerryPublishPage.h"
#include "berry/BerryShortcuts.h"
#include "berry/devtools/DevToolsWindow.h"

#ifdef BERRY_HAVE_QTTEST
#include <QtTest/QTest>
#endif

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QKeySequence>
#include <QMap>
#include <QMenu>
#include <QLineEdit>
#include <QMenuBar>
#include <QSet>
#include <QShortcut>
#include <QStringList>
#include <QTextStream>
#include <QTreeWidget>

namespace berry::devtools {

namespace {

QString nativeSequence(const QKeySequence& keys)
{
    return keys.toString(QKeySequence::NativeText);
}

QString nativePath(const QString& path)
{
    return QDir::fromNativeSeparators(path);
}

/// Emulates a real press through the window system. Every combination in the
/// registry is a single chord, so one keyClick per binding is enough.
void sendKeys(DevToolsWindow* window, const QKeySequence& keys)
{
#ifdef BERRY_HAVE_QTTEST
    for (int index = 0; index < keys.count(); ++index) {
        const QKeyCombination combination = keys[index];
        QTest::keyClick(window, combination.key(), combination.keyboardModifiers());
    }
    QApplication::processEvents();
#else
    Q_UNUSED(window);
    Q_UNUSED(keys);
#endif
}

}  // namespace

int runSelfTest(BerryPublishPage* page, DevToolsWindow* window, const QString& dir)
{
    QDir().mkpath(dir);
    QStringList lines;
    int failures = 0;

    auto pass = [&](const QString& text) { lines << QStringLiteral("OK      ") + text; };
    auto fail = [&](const QString& text) {
        ++failures;
        lines << QStringLiteral("FAIL    ") + text;
    };

    page->setSelfTest(true);
    window->setSelfTest(true);

    const QVector<shortcuts::Binding> bindings = shortcuts::bindings();

    lines << QStringLiteral("== таблица BerryShortcuts.h ==");
    QSet<QString> ids;
    QSet<QString> keys;
    for (const shortcuts::Binding& binding : bindings) {
        if (binding.id.isEmpty() || binding.keys.isEmpty()) {
            fail(QStringLiteral("пустая запись таблицы: id «%1»").arg(binding.id));
            continue;
        }
        if (ids.contains(binding.id)) {
            fail(QStringLiteral("id повторяется: %1").arg(binding.id));
        } else {
            pass(QStringLiteral("%1 · %2 — %3")
                     .arg(nativeSequence(binding.keys), binding.id, binding.what));
        }
        ids.insert(binding.id);

        const QString sequence = nativeSequence(binding.keys);
        if (keys.contains(sequence)) {
            fail(QStringLiteral("клавиша %1 назначена дважды").arg(sequence));
        }
        keys.insert(sequence);
    }

    // What the window and the page really registered: one QAction/QShortcut per
    // binding and no combination bound twice (a duplicate would fire twice).
    lines << QStringLiteral("== зарегистрированные сочетания ==");
    QSet<QString> registered;
    const QList<QAction*> actions = window->findChildren<QAction*>();
    for (QAction* action : actions) {
        for (const QKeySequence& keysOfAction : action->shortcuts()) {
            const QString sequence = nativeSequence(keysOfAction);
            if (sequence.isEmpty())
                continue;
            if (registered.contains(sequence)) {
                fail(QStringLiteral("сочетание %1 зарегистрировано дважды (%2)")
                         .arg(sequence, action->objectName()));
            }
            registered.insert(sequence);
        }
    }
    // The page lives inside the window, so findChildren on the window already
    // returns the page's shortcuts: count each object once, not twice.
    const QList<QShortcut*> windowShortcuts = window->findChildren<QShortcut*>();
    const QList<QShortcut*> pageShortcuts = page->findChildren<QShortcut*>();
    const auto belongsToPage = [page](QObject* object) {
        for (QObject* parent = object->parent(); parent; parent = parent->parent()) {
            if (parent == page)
                return true;
        }
        return false;
    };
    for (QShortcut* shortcut : windowShortcuts) {
        if (belongsToPage(shortcut))
            continue;
        const QString sequence = nativeSequence(shortcut->key());
        if (sequence.isEmpty())
            continue;
        if (registered.contains(sequence)) {
            fail(QStringLiteral("сочетание %1 зарегистрировано дважды").arg(sequence));
        }
        registered.insert(sequence);
    }
    for (QShortcut* shortcut : pageShortcuts) {
        const QString sequence = nativeSequence(shortcut->key());
        if (sequence.isEmpty())
            continue;
        if (registered.contains(sequence)) {
            fail(QStringLiteral("сочетание %1 зарегистрировано дважды").arg(sequence));
        }
        registered.insert(sequence);
    }
    for (const shortcuts::Binding& binding : bindings) {
        const QString sequence = nativeSequence(binding.keys);
        if (registered.contains(sequence)) {
            pass(QStringLiteral("%1 зарегистрировано один раз").arg(sequence));
        } else {
            fail(QStringLiteral("%1 из таблицы ни к чему не привязано").arg(sequence));
        }
    }
    for (const QString& sequence : registered) {
        if (!keys.contains(sequence)) {
            fail(QStringLiteral("%1 зарегистрировано, но его нет в таблице").arg(sequence));
        }
    }

    // An offscreen window has to be activated before the first press, otherwise
    // the very first combination is delivered to nobody and the run would
    // report a broken binding that only the harness failed to deliver.
    window->activateWindow();
    window->raise();
    window->setFocus();
    QApplication::processEvents();
    sendKeys(window, QKeySequence(Qt::Key_Shift));

    // Each binding sends its key and the handler with the same id must record
    // itself. The page and the window keep that log only in self-test mode.
    lines << QStringLiteral("== клавиша → обработчик ==");
    for (const shortcuts::Binding& binding : bindings) {
        if (binding.id == QLatin1String("space")) {
            // Space is a widget shortcut: it only exists while the file list
            // has focus, so focus it first, as a person would.
            page->focusFileList();
        }

        const int beforePage = page->selfTestLog().size();
        const int beforeWindow = window->selfTestLog().size();
        sendKeys(window, binding.keys);
        const QStringList appended = page->selfTestLog().mid(beforePage) +
                                    window->selfTestLog().mid(beforeWindow);
        if (appended.contains(binding.id)) {
            pass(QStringLiteral("%1 → %2").arg(nativeSequence(binding.keys), binding.id));
        } else {
            fail(QStringLiteral("%1 ничего не вызвал (ждали %2; вызвано: %3)")
                     .arg(nativeSequence(binding.keys), binding.id,
                          appended.isEmpty() ? QStringLiteral("ничего") : appended.join(QStringLiteral(", "))));
        }
    }

    // A widget that takes the key for text must win over a shortcut. The list's
    // Space is bound on the tree, so a focused search field still gets a space.
    page->focusSearch();
    page->setSearchText(QString());
    QApplication::processEvents();
    QWidget* focus = QApplication::focusWidget();
#ifdef BERRY_HAVE_QTTEST
    if (auto* field = qobject_cast<QLineEdit*>(focus)) {
        QTest::keyClick(field, Qt::Key_Space);
        QApplication::processEvents();
    } else {
        fail(QStringLiteral("после Ctrl+F фокус не в поле поиска (%1)")
                 .arg(focus ? focus->metaObject()->className() : "нет фокуса"));
    }
#else
    Q_UNUSED(focus);
#endif
    if (page->searchText().contains(QLatin1Char(' '))) {
        pass(QStringLiteral("Space в поле поиска остаётся пробелом, ярлык списка его не перехватывает"));
    } else {
        fail(QStringLiteral("Space в поле поиска перехвачен ярлыком списка файлов"));
    }
    page->setSearchText(QString());

    // Esc first clears the search and only leaves the window when there is
    // nothing to clear. The close is recorded by the window.
    page->setSearchText(QStringLiteral("berry"));
    sendKeys(window, shortcuts::back());
    if (page->searchText().isEmpty()) {
        pass(QStringLiteral("Esc снимает поиск"));
    } else {
        fail(QStringLiteral("Esc не снял поиск"));
    }
    const int beforeClose = window->selfTestLog().size();
    sendKeys(window, shortcuts::back());
    if (window->selfTestLog().mid(beforeClose).contains(QStringLiteral("close"))) {
        pass(QStringLiteral("Esc при пустом поиске закрывает окно (закрытие записано)"));
    } else {
        fail(QStringLiteral("Esc не дошёл до закрытия окна"));
    }

    // Menu items: every real item has an id, triggers its own handler and the
    // set of items equals the expected set — a handler without a menu item or a
    // menu item without a handler is a failure too.
    lines << QStringLiteral("== пункты меню ==");
    const QStringList titles = page->tabTitles();
    QStringList expected{ QStringLiteral("refresh"),   QStringLiteral("find"),
                          QStringLiteral("openPack"),  QStringLiteral("openInstance"),
                          QStringLiteral("openModule"), QStringLiteral("quit"),
                          QStringLiteral("publish"), QStringLiteral("publishClient"),
                          QStringLiteral("publishServer"), QStringLiteral("stop"),
                          QStringLiteral("backups"), QStringLiteral("snapshots"),
                          QStringLiteral("add"),
                          QStringLiteral("console"),
                          QStringLiteral("help"),    QStringLiteral("readme"),
                          QStringLiteral("about") };
    for (int index = 0; index < titles.size(); ++index)
        expected << QStringLiteral("tab%1").arg(index + 1);

    auto expectedRecord = [&](const QString& id) -> QString {
        if (id == QLatin1String("openPack"))
            return QStringLiteral("open:") + nativePath(page->packRoot());
        if (id == QLatin1String("openInstance"))
            return QStringLiteral("open:") + nativePath(page->instanceRoot());
        if (id == QLatin1String("openModule"))
            return QStringLiteral("open:") + nativePath(page->moduleDir());
        if (id == QLatin1String("readme"))
            return QStringLiteral("open:") +
                   nativePath(QDir(page->moduleDir()).filePath(QStringLiteral("README.md")));
        return id;
    };

    QStringList items;
    const QList<QAction*> menus = window->menuBar()->actions();
    for (QAction* top : menus) {
        QMenu* menu = top->menu();
        if (!menu) {
            fail(QStringLiteral("пункт «%1» не открывает меню").arg(top->text()));
            continue;
        }
        lines << QStringLiteral("-- %1").arg(top->text());
        for (QAction* action : menu->actions()) {
            if (action->isSeparator())
                continue;
            const QString object = action->objectName();
            if (!object.startsWith(QStringLiteral("act."))) {
                fail(QStringLiteral("пункт «%1» без id").arg(action->text()));
                continue;
            }
            const QString id = object.mid(4);
            items << id;

            // The shortcut the menu shows has to be the registry's, not just
            // any working key: a stray assignment in the menu would otherwise
            // pass the activation check while contradicting the help.
            const shortcuts::Binding* registeredBinding = nullptr;
            for (const shortcuts::Binding& candidate : bindings) {
                if (candidate.id == id) {
                    registeredBinding = &candidate;
                    break;
                }
            }
            const QString shown = action->shortcut().isEmpty()
                                      ? QString()
                                      : nativeSequence(action->shortcut());
            if (registeredBinding) {
                const QString wanted = nativeSequence(registeredBinding->keys);
                if (shown == wanted)
                    pass(QStringLiteral("%1: подпись сочетания «%2» совпадает с реестром").arg(id, shown));
                else
                    fail(QStringLiteral("%1: в меню «%2», а в реестре «%3»").arg(id, shown, wanted));
            } else if (shown.isEmpty()) {
                pass(QStringLiteral("%1: сочетания нет ни в меню, ни в реестре").arg(id));
            } else {
                fail(QStringLiteral("%1: в меню показано «%2», а в реестре такого сочетания нет")
                         .arg(id, shown));
            }

            const QString want = expectedRecord(id);
            const int beforePage = page->selfTestLog().size();
            const int beforeWindow = window->selfTestLog().size();
            action->trigger();
            QApplication::processEvents();
            const QStringList appended = page->selfTestLog().mid(beforePage) +
                                        window->selfTestLog().mid(beforeWindow);
            if (appended.contains(want)) {
                pass(QStringLiteral("%1 (%2) → %3").arg(id, action->text(), want));
            } else {
                fail(QStringLiteral("%1 (%2) вызвал %3, ждали %4")
                         .arg(id, action->text(),
                              appended.isEmpty() ? QStringLiteral("ничего") : appended.join(QStringLiteral(", ")),
                              want));
            }
        }
    }

    for (const QString& id : expected) {
        if (!items.contains(id)) {
            fail(QStringLiteral("в меню нет пункта %1 (обработчик без пункта меню)").arg(id));
        }
    }
    for (const QString& id : items) {
        if (!expected.contains(id)) {
            fail(QStringLiteral("пункт меню %1 без ожидаемого обработчика").arg(id));
        }
    }

    // The help dialog has to render exactly the registered table, row for row.
    lines << QStringLiteral("== справка и таблица ==");
    const QStringList rows = window->shortcutHelpRows();
    const QVector<QPair<QString, QString>> table = shortcuts::table();
    if (rows.size() != table.size()) {
        fail(QStringLiteral("в справке %1 строк, в таблице %2").arg(rows.size()).arg(table.size()));
    } else {
        for (int index = 0; index < rows.size(); ++index) {
            const QString want = nativeSequence(shortcuts::bindings().at(index).keys) + QLatin1Char('|') +
                                 table.at(index).second;
            if (rows.at(index) == want) {
                pass(QStringLiteral("справка: %1").arg(rows.at(index)));
            } else {
                fail(QStringLiteral("справка: «%1», ждали «%2»").arg(rows.at(index), want));
            }
        }
    }

    // The version in the title and «О программе» must be the build's version.
    lines << QStringLiteral("== версия ==");
    const QString version = QStringLiteral(BERRY_DEVTOOLS_VERSION);
    if (QCoreApplication::applicationVersion() == version) {
        pass(QStringLiteral("applicationVersion %1 совпадает со сборкой").arg(version));
    } else {
        fail(QStringLiteral("applicationVersion «%1», а сборка %2")
                 .arg(QCoreApplication::applicationVersion(), version));
    }
    if (window->windowTitle().contains(version)) {
        pass(QStringLiteral("заголовок окна содержит версию %1").arg(version));
    } else {
        fail(QStringLiteral("в заголовке окна нет версии %1: «%2»").arg(version, window->windowTitle()));
    }
    const QString about = window->aboutText();
    if (about.contains(version)) {
        pass(QStringLiteral("«О программе» содержит версию %1 и пути сборки").arg(version));
    } else {
        fail(QStringLiteral("в «О программе» нет версии %1").arg(version));
    }

    window->setSelfTest(false);
    page->setSelfTest(false);

    lines << QStringLiteral("итог: связей %1, провалов %2").arg(bindings.size()).arg(failures);
    lines << QStringLiteral("версия %1 · модуль %2 · пак %3 · Qt %4")
                 .arg(version, QDir::toNativeSeparators(page->moduleDir()),
                      QDir::toNativeSeparators(page->packRoot()), QStringLiteral(QT_VERSION_STR));

    QFile file(QDir(dir).filePath(QStringLiteral("selftest.log")));
    const bool written = file.open(QIODevice::WriteOnly | QIODevice::Text);
    if (written) {
        QTextStream stream(&file);
        for (const QString& line : lines)
            stream << line << '\n';
        stream << (failures == 0 ? "РЕЗУЛЬТАТ: OK" : "РЕЗУЛЬТАТ: ЕСТЬ ПРОВАЛЫ") << '\n';
    }

    for (const QString& line : lines)
        qInfo().noquote() << line;
    qInfo().noquote() << (failures == 0 ? "self-test: OK" : "self-test: FAILED");

    return failures == 0 ? 0 : 1;
}

}  // namespace berry::devtools
