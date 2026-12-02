// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

// Entry point of the developer module's editor.
//
// The editor used to be a page of the launcher build. It is now its own
// executable compiled from the same sources (BerryPublishPage, DevConsole), so
// players never ship the publishing code and the author does not need the
// launcher running to publish the pack.

#include "berry/BerryDevTools.h"
#include "berry/BerryPublishPage.h"
#include "berry/BerryTheme.h"
#include "berry/DevConsole.h"
#include "berry/devtools/DevToolsHost.h"
#include "berry/devtools/DevToolsSelfTest.h"
#include "berry/devtools/DevToolsWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QStyleFactory>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include <functional>
#include <memory>
#include <vector>

// Written by CMake from the launcher's own version, so the module never reports
// a version the build it came from does not have.
#ifndef BERRY_DEVTOOLS_VERSION
#define BERRY_DEVTOOLS_VERSION "dev"
#endif

namespace {

/// Writes diagnostics to a file: the module is a GUI program with no console,
/// so a start that fails on a bad instance would otherwise leave no trace.
void installLogHandler(const QString& path)
{
    static QString logPath = path;
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& message) {
        QFile file(logPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
            return;
        const char* level = type == QtWarningMsg   ? "warning: "
                            : type == QtCriticalMsg ? "critical: "
                            : type == QtFatalMsg    ? "fatal: "
                                                    : "info: ";
        QTextStream stream(&file);
        stream << QDateTime::currentDateTime().toString(Qt::ISODate) << ' ' << level << message << '\n';
    });
}

struct ShotQueue {
    std::vector<std::function<void()>> steps;
    int index = 0;
};

ShotQueue& shotQueue()
{
    static ShotQueue queue;
    return queue;
}

void runNextShot(ShotQueue* queue)
{
    if (queue->index >= static_cast<int>(queue->steps.size())) {
        QCoreApplication::quit();
        return;
    }
    queue->steps[queue->index++]();
    QTimer::singleShot(260, qApp, [queue] { runNextShot(queue); });
}

/// Review hook: every area of the editor is rendered into `dir`, then the
/// program exits. Same screens the author sees, no mouse involved.
void captureShots(berry::DevToolsWindow* window, berry::BerryPublishPage* page, const QString& dir,
                  const QString& devToolsDir, const QString& packRoot)
{
    QDir().mkpath(dir);

    ShotQueue& queue = shotQueue();
    queue.steps.clear();
    queue.index = 0;

    const QStringList tabs{ QStringLiteral("tab-1-Файлы.png"), QStringLiteral("tab-2-Клиентские.png"),
                            QStringLiteral("tab-3-Предпросмотр.png"), QStringLiteral("tab-4-Публикации.png"),
                            QStringLiteral("tab-5-Сервер.png") };
    for (int index = 0; index < tabs.size(); ++index) {
        const QString name = tabs.at(index);
        queue.steps.push_back([window, page, dir, index, name] {
            page->showTab(index);
            QApplication::processEvents();
            window->grab().save(QDir(dir).filePath(name));
        });
    }

    queue.steps.push_back([page, dir] { page->captureBackups(QDir(dir).filePath(QStringLiteral("dialog-backups.png"))); });

    // The help is generated from the same table the shortcuts are bound from,
    // so the snapshot also proves the two cannot disagree.
    queue.steps.push_back(
        [window, dir] { window->captureShortcuts(QDir(dir).filePath(QStringLiteral("dialog-shortcuts.png"))); });

    queue.steps.push_back([dir, devToolsDir, packRoot] {
        berry::DevConsole console(devToolsDir, packRoot);
        console.show();
        QApplication::processEvents();
        console.grab().save(QDir(dir).filePath(QStringLiteral("dialog-console.png")));
        console.close();
    });

    QTimer::singleShot(700, qApp, [] { runNextShot(&shotQueue()); });
}

/// Brings the editor window forward from minimized, from behind other windows
/// or from another desktop, and takes the focus where Windows allows it.
void bringEditorForward(berry::DevToolsWindow* window)
{
    if (!window)
        return;
    if (window->isMinimized())
        window->showNormal();
    else
        window->show();
    window->raise();
    window->activateWindow();
#ifdef Q_OS_WIN
    auto* handle = reinterpret_cast<HWND>(window->winId());
    const HWND foreground = GetForegroundWindow();
    const DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD self = GetCurrentThreadId();
    // Windows only lets the foreground process move focus. Attaching to its
    // input queue for this one call is the documented way for an application
    // that was asked to come forward to actually reach the front.
    const bool attached = foregroundThread != 0 && foregroundThread != self &&
                          AttachThreadInput(self, foregroundThread, TRUE);
    BringWindowToTop(handle);
    SetForegroundWindow(handle);
    if (attached)
        AttachThreadInput(self, foregroundThread, FALSE);
#endif
}

}  // namespace

int main(int argc, char* argv[])
{
    // The launcher picks Fusion before its Application exists; the module has no
    // Application, so it does it here and then applies the same theme.
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("berry-devtools"));
    QCoreApplication::setApplicationVersion(QStringLiteral(BERRY_DEVTOOLS_VERSION));
    QApplication::setApplicationDisplayName(QStringLiteral("BerryTrip — редактор сборки"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("BerryTrip build editor (developer module)"));
    parser.addHelpOption();
    const QCommandLineOption instanceOption(QStringLiteral("instance"),
                                            QStringLiteral("Instance folder (overrides INSTANCE_DIR)"),
                                            QStringLiteral("folder"));
    const QCommandLineOption shotOption(QStringLiteral("shot"),
                                        QStringLiteral("Render every tab to PNG in <folder> and exit"),
                                        QStringLiteral("folder"));
    const QCommandLineOption selfTestOption(QStringLiteral("self-test"),
                                            QStringLiteral("Send every shortcut and menu item, write <folder>/selftest.log and exit"),
                                            QStringLiteral("folder"));
    const QCommandLineOption opsOption(
        QStringLiteral("ops"),
        QStringLiteral("Run build operations without dialogs (ACTION|ARG|…), log the result and exit"),
        QStringLiteral("spec"));
    parser.addOption(instanceOption);
    parser.addOption(shotOption);
    parser.addOption(selfTestOption);
    parser.addOption(opsOption);
    parser.process(app);

    berry::theme::init();
    berry::theme::applyApplication();

    const QString devToolsDir = berry::findDevToolsDir(berry::devtools::dataRoot(), QCoreApplication::applicationDirPath(),
                                                       berry::devToolsOverrideDir());
    const QString shotDir = parser.value(shotOption);
    const QString selfTestDir = parser.value(selfTestOption);
    const QStringList ops = parser.values(opsOption);
    // Screen, behaviour and operation runs are not "the editor a developer
    // works in": they take no channel, so a normal editor can stay open.
    const bool review = !shotDir.isEmpty() || !selfTestDir.isEmpty() || !ops.isEmpty();
    const QString logPath = shotDir.isEmpty()
                                ? QDir(berry::devtools::dataRoot()).filePath(QStringLiteral("berry-devtools.log"))
                                : QDir(shotDir).filePath(QStringLiteral("qt.log"));
    QDir().mkpath(QFileInfo(logPath).absolutePath());
    installLogHandler(logPath);

    // A first line on disk, not through Qt's logging: a start that dies early
    // (no instance, wrong folder) must still leave a trace to look at.
    {
        QFile file(logPath);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream stream(&file);
            stream << QDateTime::currentDateTime().toString(Qt::ISODate) << " start module=" << devToolsDir
                   << " instance=" << parser.value(instanceOption) << '\n';
        }
    }

    QString instanceRoot = parser.value(instanceOption);
    if (instanceRoot.isEmpty())
        instanceRoot = berry::devtools::expandPathVars(
            berry::devtools::envValue(devToolsDir, QStringLiteral("INSTANCE_DIR")));
    if (instanceRoot.isEmpty()) {
        qCritical("Нет инстанса: передай --instance или заполни INSTANCE_DIR в .env модуля.");
        QMessageBox::critical(nullptr, QObject::tr("Редактор сборки"),
                              QObject::tr("Не указан инстанс.\nОткрой редактор из карточки «Сборка» в лаунчере "
                                          "или заполни INSTANCE_DIR в .env модуля разработчика."));
        return 2;
    }
    if (!QFileInfo::exists(instanceRoot)) {
        qCritical("Инстанс не найден: %s", qUtf8Printable(instanceRoot));
        QMessageBox::critical(nullptr, QObject::tr("Редактор сборки"),
                              QObject::tr("Инстанс не найден:\n%1").arg(QDir::toNativeSeparators(instanceRoot)));
        return 3;
    }

    // One editor per instance, claimed before any page is built: two starts in
    // the same moment cannot both end up with a window, and the one that loses
    // leaves without touching a state file.
    // One channel per editor build (see editorBuildTag): a window of an older
    // build cannot answer this one, so this launcher press reaches this build.
    const QString buildTag = berry::editorBuildTag(QCoreApplication::applicationFilePath());

    berry::DevToolsWindow* window = nullptr;
    std::unique_ptr<berry::EditorChannel> channel;
    if (!review) {
        channel = std::make_unique<berry::EditorChannel>(instanceRoot, buildTag, [&window] {
            qInfo("raise: другой запуск попросил окно вперёд");
            bringEditorForward(window);
        });
        bool claimed = false;
        for (int attempt = 0; attempt < 8 && !claimed; ++attempt) {
            claimed = channel->claim();
            if (claimed)
                break;
            // The editor that won the race may still be building its window; it
            // answers as soon as its event loop runs.
            if (berry::askRunningEditor(instanceRoot, buildTag, 300) == berry::EditorProbe::Raised) {
                qInfo("редактор этого инстанса уже открыт: попросил его окно выйти вперёд");
                return 0;
            }
            QThread::msleep(100);
        }
        if (!claimed)
            qWarning("инстанс занят, но никто не ответил: окно открыто без канала");
    }

    auto* instance = new berry::devtools::Instance(instanceRoot);
    auto* page = new berry::BerryPublishPage(instance);
    page->opened();

    window = new berry::DevToolsWindow(page);
    if (ops.isEmpty())
        window->show();
    // What the window opened with: the launcher hands over an instance, and the
    // page picks the build from there. One line on disk is what a real start
    // from the launcher can be checked against.
    qInfo("editor build=%s root=%s", qUtf8Printable(page->workingBuild()),
          qUtf8Printable(page->buildRoot()));

    // Operation run: the same functions the dialogs call, without a dialog, so
    // a real edit can be exercised and read back from the log.
    if (!ops.isEmpty()) {
        int code = 0;
        for (const QString& spec : ops) {
            const QString result = page->reviewOperation(spec);
            qInfo("ops %s -> %s", qUtf8Printable(spec),
                  result.isEmpty() ? "OK" : qUtf8Printable(QStringLiteral("FAIL: ") + result));
            if (!result.isEmpty())
                code = 1;
        }
        const QString output = page->scriptLog();
        if (!output.isEmpty())
            qInfo("ops script log:\n%s", qUtf8Printable(output));
        delete window;
        delete instance;
        return code;
    }

    if (!shotDir.isEmpty())
        captureShots(window, page, shotDir, devToolsDir, page->packRoot());

    // Behaviour run: every key and menu item actually reaches its handler.
    // Publishing, uploading, stopping and opening are recorded, not done.
    if (!selfTestDir.isEmpty()) {
        const int result = berry::devtools::runSelfTest(page, window, selfTestDir);
        delete window;
        delete instance;
        return result;
    }

    const int code = app.exec();
    delete window;
    delete instance;
    return code;
}
