// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "DevConsole.h"

#include "BerryTheme.h"

#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextCursor>
#include <QVBoxLayout>

namespace berry {

namespace {

QString envValue(const QString& dir, const QString& key)
{
    QFile file(QDir(dir).filePath(QStringLiteral(".env")));
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const int equals = line.indexOf(QLatin1Char('='));
        if (equals <= 0 || line.left(equals).trimmed() != key)
            continue;
        QString value = line.mid(equals + 1).trimmed();
        if (value.size() >= 2 && (value.front() == QLatin1Char('"') || value.front() == QLatin1Char('\'')) &&
            value.front() == value.back())
            value = value.mid(1, value.size() - 2);
        return value;
    }
    return QString();
}

QString monoFamily()
{
    const QStringList wanted{ QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                              QStringLiteral("JetBrains Mono"), QStringLiteral("DejaVu Sans Mono"),
                              QStringLiteral("Courier New") };
    const QStringList installed = QFontDatabase::families();
    for (const QString& name : wanted) {
        if (installed.contains(name, Qt::CaseInsensitive))
            return name;
    }
    return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
}

/// Same lookup order as the developer module's push.py: .env, PATH, then the Go install.
QString findPackwiz(const QString& devToolsDir)
{
    const QString configured = envValue(devToolsDir, QStringLiteral("PACKWIZ_EXE"));
    if (!configured.isEmpty() && QFileInfo::exists(configured))
        return configured;
    const QString found = QStandardPaths::findExecutable(QStringLiteral("packwiz"));
    if (!found.isEmpty())
        return found;
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    const QStringList candidates{
        QDir::home().filePath(QStringLiteral("go/bin/packwiz.exe")),
        local.isEmpty() ? QString() : local + QStringLiteral("/Programs/Go/bin/packwiz.exe"),
        QStringLiteral("C:/Program Files/Go/bin/packwiz.exe"),
    };
    for (const QString& candidate : candidates) {
        if (!candidate.isEmpty() && QFileInfo::exists(candidate))
            return candidate;
    }
    return QString();
}

}  // namespace

DevConsole::DevConsole(const QString& devToolsDir, const QString& packRoot, QWidget* parent)
    : QDialog(parent), m_devToolsDir(devToolsDir)
{
    const QDir pack(packRoot);
    if (!packRoot.isEmpty() && QFileInfo::exists(pack.filePath(QStringLiteral("pack.toml"))))
        m_workDir = pack.absolutePath();
    else
        m_workDir = QFileInfo(devToolsDir).absolutePath();
    m_packwiz = findPackwiz(devToolsDir);

    buildUi();

    append(tr("BerryTrip · консоль разработчика"));
    append(tr("Рабочая папка: %1").arg(QDir::toNativeSeparators(m_workDir)));
    if (m_packwiz.isEmpty())
        append(tr("packwiz не найден: укажи PACKWIZ_EXE в .env модуля разработчика или добавь его в PATH."));
    else
        append(tr("packwiz: %1").arg(QDir::toNativeSeparators(m_packwiz)));
    append(QString());
}

DevConsole::~DevConsole()
{
    if (m_process) {
        m_process->kill();
        m_process->waitForFinished(1500);
    }
}

void DevConsole::buildUi()
{
    setWindowTitle(tr("Консоль инстанса"));
    setMinimumSize(860, 560);
    resize(1000, 680);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 16);
    root->setSpacing(10);

    auto* title = new QLabel(tr("Консоль инстанса"), this);
    title->setFont(theme::ui(20, QFont::DemiBold));
    root->addWidget(title);

    auto* subtitle = new QLabel(tr("Только для разработчиков. Команды выполняются в папке сборки: отсюда можно "
                                    "скачать мод, обновить индекс пака и сразу увидеть ответ packwiz."),
                                this);
    subtitle->setWordWrap(true);
    subtitle->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    root->addWidget(subtitle);

    auto* presets = new QHBoxLayout();
    presets->setSpacing(8);

    auto* refresh = new QPushButton(tr("Обновить пак"), this);
    refresh->setFixedHeight(32);
    connect(refresh, &QPushButton::clicked, this, [this] { run(QStringLiteral("packwiz refresh")); });
    presets->addWidget(refresh);

    auto* update = new QPushButton(tr("Обновить моды"), this);
    update->setFixedHeight(32);
    connect(update, &QPushButton::clicked, this, [this] { run(QStringLiteral("packwiz update --all")); });
    presets->addWidget(update);

    auto* download = new QPushButton(tr("Скачать мод"), this);
    download->setFixedHeight(32);
    connect(download, &QPushButton::clicked, this, [this] {
        m_input->setText(QStringLiteral("packwiz modrinth add "));
        m_input->setFocus();
        m_input->setCursorPosition(m_input->text().size());
    });
    presets->addWidget(download);

    auto* clear = new QPushButton(tr("Очистить"), this);
    clear->setFixedHeight(32);
    connect(clear, &QPushButton::clicked, this, [this] { m_log->clear(); });
    presets->addWidget(clear);
    presets->addStretch(1);
    root->addLayout(presets);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(5000);
    m_log->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    QFont mono;
    mono.setFamily(monoFamily());
    mono.setPixelSize(12);
    m_log->setFont(mono);
    root->addWidget(m_log, 1);

    auto* promptRow = new QHBoxLayout();
    promptRow->setSpacing(8);

    auto* caret = new QLabel(QStringLiteral("›"), this);
    caret->setFont(theme::ui(16, QFont::DemiBold));
    caret->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Accent.name()));
    promptRow->addWidget(caret);

    m_input = new QLineEdit(this);
    m_input->setPlaceholderText(tr("Например: packwiz modrinth add sodium"));
    m_input->setFont(mono);
    m_input->setMinimumHeight(36);
    promptRow->addWidget(m_input, 1);

    m_runButton = new QPushButton(tr("Выполнить"), this);
    m_runButton->setObjectName(QStringLiteral("primary"));
    m_runButton->setMinimumHeight(36);
    promptRow->addWidget(m_runButton);

    m_stopButton = new QPushButton(tr("Остановить"), this);
    m_stopButton->setMinimumHeight(36);
    m_stopButton->setEnabled(false);
    promptRow->addWidget(m_stopButton);
    root->addLayout(promptRow);

    m_state = new QLabel(tr("Готово. Вверх/вниз — история команд."), this);
    m_state->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    root->addWidget(m_state);

    connect(m_runButton, &QPushButton::clicked, this, [this] { run(m_input->text()); });
    connect(m_input, &QLineEdit::returnPressed, this, [this] { run(m_input->text()); });
    connect(m_stopButton, &QPushButton::clicked, this, &DevConsole::stop);
    m_input->installEventFilter(this);

    theme::apply(this);
}

QString DevConsole::resolveCommand(const QString& command) const
{
    const QString trimmed = command.trimmed();
    // Only a bare "packwiz" call is redirected to the resolved executable; a
    // full path typed by the developer is already what they meant.
    if (!trimmed.startsWith(QStringLiteral("packwiz"), Qt::CaseInsensitive))
        return trimmed;
    if (m_packwiz.isEmpty())
        return trimmed;
    if (trimmed.size() > 7 && !trimmed.at(7).isSpace())
        return trimmed;
    return QStringLiteral("\"%1\"%2").arg(QDir::toNativeSeparators(m_packwiz), trimmed.mid(7));
}

void DevConsole::run(const QString& command)
{
    const QString text = command.trimmed();
    if (text.isEmpty() || m_process)
        return;

    m_history.removeAll(text);
    m_history.append(text);
    m_historyIndex = m_history.size();
    m_input->clear();

    append(QStringLiteral("› %1").arg(text));
    m_state->setText(tr("Выполняется…"));

    auto* process = new QProcess(this);
    m_process = process;
    process->setWorkingDirectory(m_workDir);
    process->setProcessChannelMode(QProcess::MergedChannels);

    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        const QString chunk = QString::fromLocal8Bit(process->readAllStandardOutput());
        if (chunk.isEmpty())
            return;
        QTextCursor cursor(m_log->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(chunk);
        m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        append(tr("Не удалось запустить команду: %1").arg(process->errorString()));
        if (m_process == process)
            m_process = nullptr;
        process->deleteLater();
        refreshState();
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process](int code, QProcess::ExitStatus status) {
                append(status == QProcess::CrashExit ? tr("— остановлено") : tr("— готово, код %1").arg(code));
                if (m_process == process)
                    m_process = nullptr;
                process->deleteLater();
                refreshState();
            });

#ifdef Q_OS_WIN
    process->start(QStringLiteral("powershell.exe"),
                   { QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                     QStringLiteral("-Command"), resolveCommand(text) });
#else
    process->start(QStringLiteral("/bin/sh"), { QStringLiteral("-c"), resolveCommand(text) });
#endif

    refreshState();
}

void DevConsole::stop()
{
    if (!m_process)
        return;
    m_state->setText(tr("Останавливаю…"));
    m_process->kill();
}

void DevConsole::append(const QString& text)
{
    if (m_log)
        m_log->appendPlainText(text);
}

void DevConsole::refreshState()
{
    const bool running = m_process != nullptr;
    if (m_runButton)
        m_runButton->setEnabled(!running);
    if (m_stopButton)
        m_stopButton->setEnabled(running);
    if (m_state && !running)
        m_state->setText(tr("Готово. Вверх/вниз — история команд."));
}

void DevConsole::closeEvent(QCloseEvent* event)
{
    if (m_process)
        m_process->kill();
    QDialog::closeEvent(event);
}

bool DevConsole::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down) {
            if (m_history.isEmpty())
                return true;
            if (key->key() == Qt::Key_Up)
                m_historyIndex = qMax(0, m_historyIndex - 1);
            else
                m_historyIndex = qMin(m_history.size(), m_historyIndex + 1);
            m_input->setText(m_historyIndex < m_history.size() ? m_history.at(m_historyIndex) : QString());
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

}  // namespace berry
