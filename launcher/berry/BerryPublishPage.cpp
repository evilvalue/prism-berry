// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "BerryPublishPage.h"

#include "BerryDevTools.h"
#include "BerryDevToolsPages.h"
#include "BerryShortcuts.h"
#include "BerryTheme.h"
#include "DevConsole.h"

#include "berry/devtools/DevToolsHost.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPoint>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSet>
#include <QSplitter>
#include <QTextStream>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTextCursor>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>


namespace berry {

namespace {

QString field(const QString& text, const QString& key)
{
    const QRegularExpression re(QStringLiteral("(?m)^\\s*%1\\s*=\\s*\"([^\"]*)\"").arg(QRegularExpression::escape(key)));
    const auto match = re.match(text);
    return match.hasMatch() ? match.captured(1) : QString();
}

/// Stable identifier for a file/mods key: letters and digits only, lower case.
QString slug(const QString& value)
{
    QString out;
    out.reserve(value.size());
    for (const QChar character : value) {
        if (character.isLetterOrNumber())
            out.append(character.toLower());
    }
    return out;
}

QString humanSize(qint64 bytes)
{
    if (bytes <= 0)
        return QString();
    if (bytes >= 1024LL * 1024LL)
        return QStringLiteral("%1 МБ").arg(bytes / 1048576.0, 0, 'f', 1);
    return QStringLiteral("%1 КБ").arg(bytes / 1024.0, 0, 'f', 0);
}

bool isHiddenPath(const QString& path)
{
    const auto parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const auto& part : parts) {
        if (part.startsWith(QLatin1Char('.')))
            return true;
    }
    return false;
}

/// The author's credentials, not pack content: the Telegram login token, the
/// legacy link file and the TLS keystore. They live under config/ like normal
/// files, so without this the publish page offered them by default and the
/// token would have been uploaded into the public pack and both archives.
bool isSecretPath(const QString& path)
{
    const QString lower = path.toLower();
    if (lower.endsWith(".p12") || lower.endsWith(".pfx") || lower.endsWith(".keystore") || lower.endsWith(".jks"))
        return true;
    if (!lower.contains(QLatin1String("berryauth")) && !lower.contains(QLatin1String("berrytrip")))
        return false;
    return lower.contains(QLatin1String("token")) || lower.contains(QLatin1String("link")) ||
           lower.contains(QLatin1String("secret")) || lower.contains(QLatin1String("password"));
}

/// MD5 of a file, used to tell a real content change from a copied copy.
QString fileDigest(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    QCryptographicHash hash(QCryptographicHash::Md5);
    if (!hash.addData(&file))
        return QString();
    return QString::fromLatin1(hash.result().toHex());
}

bool sameContent(const QString& left, const QString& right)
{
    const QFileInfo a(left);
    const QFileInfo b(right);
    if (!a.isFile() || !b.isFile() || a.size() != b.size())
        return false;
    return fileDigest(left) == fileDigest(right);
}

QJsonObject readJsonObject(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

/// Output of a git command in the pack, or nothing when git or the repository
/// is missing. The releases tab reads the commit players update from and how
/// much the pack has moved since; a machine without git still shows the rest.
QString gitOutput(const QString& dir, const QStringList& args)
{
    if (dir.isEmpty() || !QFileInfo(dir).isDir())
        return QString();
    QProcess process;
    process.setWorkingDirectory(dir);
    process.start(QStringLiteral("git"), args);
    if (!process.waitForStarted(2000) || !process.waitForFinished(4000))
        return QString();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return QString();
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

/// Stable key for one instance inside .publish-state.json.
QString instanceKey(const QString& gameRoot)
{
    if (gameRoot.isEmpty())
        return QStringLiteral("default");
    return QDir::fromNativeSeparators(QDir(gameRoot).absolutePath());
}

struct BackupEntry {
    QString name;
    QJsonObject meta;
};

/// Newest first; a folder without a readable manifest is not a backup.
QVector<BackupEntry> readBackups(const QDir& dir)
{
    QVector<BackupEntry> entries;
    const QStringList names = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
    for (const QString& name : names) {
        QJsonObject meta = readJsonObject(dir.filePath(name + QStringLiteral("/manifest.json")));
        if (!meta.isEmpty())
            entries.append(BackupEntry{ name, meta });
    }
    return entries;
}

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

/// packwiz the way DevConsole and push.py find it: the module's .env first,
/// then PATH, then the usual Go install locations. Installing a mod from
/// Modrinth is the one thing here that cannot be done without it.
QString findPackwizBinary(const QString& devToolsDir)
{
    QString configured = envValue(devToolsDir, QStringLiteral("PACKWIZ_EXE"));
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

QString folderForKind(const QString& kind)
{
    if (kind == QLatin1String("resourcepacks"))
        return QStringLiteral("resourcepacks");
    if (kind == QLatin1String("shaderpacks"))
        return QStringLiteral("shaderpacks");
    return QStringLiteral("mods");
}

}  // namespace

QString BerryPublishPage::devToolsDir()
{
    // Publishing tools are a separate module, installed next to the launcher
    // instead of shipped with it: players never have this folder.
    return berry::findDevToolsDir(devtools::dataRoot(), QCoreApplication::applicationDirPath(),
                                  berry::devToolsOverrideDir());
}

BerryPublishPage::BerryPublishPage(devtools::Instance* instance, QWidget* parent)
    : QWidget(parent), m_instance(instance), m_gameRoot(instance ? instance->gameRoot() : QString())
{
    m_devToolsDir = devToolsDir();
    m_packRoot = devtools::expandPathVars(envValue(m_devToolsDir, QStringLiteral("PACKWIZ_DIR")));
    if (m_packRoot.isEmpty() && !m_gameRoot.isEmpty())
        m_packRoot = QDir(m_gameRoot).filePath(QStringLiteral("packwiz"));
    m_publishRoot = devtools::expandPathVars(envValue(m_devToolsDir, QStringLiteral("PUBLISH_DIR")));

    loadState();

    // The editor window is shared with Prism's console and restores whatever
    // size it had; give the publish page enough room for its table.
    setMinimumSize(900, 520);

    buildUi();
    scan();
    populate();

    // Verification hook: one dialog-free operation inside the real window, so
    // the pages, the junction and the snapshot files are the ones a developer
    // gets (specs in reviewOperation). Cleared before running: the window
    // restarted on another snapshot must not repeat it.
    const QByteArray operation = qgetenv("BERRY_DEVTOOLS_OP");
    if (!operation.isEmpty()) {
        qunsetenv("BERRY_DEVTOOLS_OP");
        const QString spec = QString::fromUtf8(operation);
        QTimer::singleShot(2500, this, [this, spec] {
            const QString error = reviewOperation(spec);
            const QString result =
                QStringLiteral("op %1: %2").arg(spec, error.isEmpty() ? QStringLiteral("ok") : error);
            berry::logEditorStart(result);
            const QString report = qEnvironmentVariable("BERRY_DEVTOOLS_OP_REPORT");
            if (!report.isEmpty()) {
                QFile file(report);
                if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
                    QTextStream(&file) << result << '\n';
            }
            if (qEnvironmentVariableIsSet("BERRY_DEVTOOLS_OP_QUIT"))
                QTimer::singleShot(500, qApp, &QCoreApplication::quit);
        });
    }
}

QIcon BerryPublishPage::icon() const
{
    return theme::icon(theme::Icon::Download, theme::Text);
}

bool BerryPublishPage::apply()
{
    if (!m_publishing)
        return true;
    setStatus(tr("Публикация ещё идёт — окно закроется после её окончания."), theme::Warn);
    return false;
}

bool BerryPublishPage::shouldDisplay() const
{
    // The page comes with the developer module: publishing pushes the pack and
    // uploads jars to the server, so a normal launcher install never has it.
    return !m_devToolsDir.isEmpty();
}

void BerryPublishPage::openedImpl()
{
    if (m_publishing)
        return;

    // The developer may have added or removed files on the other pages of this
    // window, so rescan. The ticks themselves live in .publish-state.json and
    // survive both this rescan and a launcher restart.
    loadState();
    refreshBuilds();
    scan();
    populate();
    loadClients();
    if (m_tabs)
        m_tabs->setCurrentIndex(qBound(0, m_savedTab, m_tabs->count() - 1));
}

QString BerryPublishPage::stateKey(Category category)
{
    switch (category) {
        case Mods:
            return QStringLiteral("mods");
        case ResourcePacks:
            return QStringLiteral("resourcepacks");
        case Shaders:
            return QStringLiteral("shaders");
        case Configs:
            return QStringLiteral("configs");
        case Emotes:
            return QStringLiteral("emotes");
        case ClientFiles:
            return QStringLiteral("clientfiles");
        default:
            return QStringLiteral("all");
    }
}

QString BerryPublishPage::statePath() const
{
    if (m_devToolsDir.isEmpty())
        return QString();
    return QDir(m_devToolsDir).filePath(QStringLiteral(".publish-state.json"));
}

QString BerryPublishPage::backupsDir() const
{
    if (m_devToolsDir.isEmpty())
        return QString();
    return QDir(m_devToolsDir).filePath(QStringLiteral("backups"));
}

void BerryPublishPage::loadState()
{
    m_categoryEnabled.clear();
    m_overrides.clear();

    const QJsonObject root = readJsonObject(statePath());
    // 0.9.7 kept one flat record for every instance. New files hold a block per
    // instance, so publishing from another instance cannot inherit a tick meant
    // for this one.
    const QJsonObject instances = root.value(QStringLiteral("instances")).toObject();
    const QJsonObject state = instances.isEmpty() ? root : instances.value(instanceKey(m_gameRoot)).toObject();

    const QJsonObject categories = state.value(QStringLiteral("categories")).toObject();
    for (int value = Mods; value <= ClientFiles; ++value) {
        const QString key = stateKey(static_cast<Category>(value));
        if (categories.contains(key))
            m_categoryEnabled.insert(value, categories.value(key).toBool());
    }

    const QJsonObject files = state.value(QStringLiteral("files")).toObject();
    for (auto it = files.begin(); it != files.end(); ++it)
        m_overrides.insert(it.key(), it.value().toBool());

    for (int value = Mods; value <= ClientFiles; ++value) {
        if (m_categoryEnabled.contains(value))
            continue;
        // A new build ships the pack itself. The author's own options.txt and
        // server list are the first thing to leave out, and stay out until
        // they are ticked once - that choice is remembered too.
        m_categoryEnabled.insert(value, static_cast<Category>(value) != ClientFiles);
    }

    // The shape of the list itself: which folders were folded away, which
    // section and which tab the author was looking at when he closed the window.
    m_expandedFolded.clear();
    const QJsonObject expanded = state.value(QStringLiteral("expanded")).toObject();
    for (auto it = expanded.begin(); it != expanded.end(); ++it)
        m_expandedFolded.insert(it.key(), it.value().toBool());
    m_savedCategory = state.value(QStringLiteral("category")).toInt(-1);
    m_savedTab = state.value(QStringLiteral("tab")).toInt(0);
    // Which build the author was editing: a snapshot stays selected across
    // restarts, exactly like the tabs and the ticked files. Without a saved
    // choice the editor opens the build players are on, because that is the one
    // a build editor is normally used for; with no snapshots it stays on the
    // live pack.
    m_build = state.value(QStringLiteral("build")).toString();
    if (!state.contains(QStringLiteral("build"))) {
        // The window was opened on one snapshot (DevToolsMain exports its
        // name), and that is the folder the editor pages actually write into;
        // the newest active build is only a fallback for a window without one.
        QString opened = QString::fromUtf8(qgetenv("BERRY_DEVTOOLS_SNAPSHOT_NAME"));
        if (opened.isEmpty())
            opened = activeSnapshot();
        if (!opened.isEmpty())
            m_build = opened;
    }
}

bool BerryPublishPage::categoryEnabled(Category category) const
{
    return m_categoryEnabled.value(static_cast<int>(category), category != ClientFiles);
}

bool BerryPublishPage::defaultSelected(const Item& item) const
{
    if (item.locked)
        return true;
    // A jar that is not in the pack yet is the author's own experiment until
    // it is ticked once.
    if (item.local)
        return false;
    return categoryEnabled(item.category);
}

void BerryPublishPage::applyState()
{
    // A server-only mod is never "left out": its check is disabled and the
    // pack must keep it, so a stale saved tick can never remove it.
    for (auto& item : m_items)
        item.selected = item.locked ? true : m_overrides.value(item.relPath, defaultSelected(item));
}

bool BerryPublishPage::saveState()
{
    const QString path = statePath();
    if (path.isEmpty())
        return false;

    QJsonObject categories;
    for (int value = Mods; value <= ClientFiles; ++value)
        categories.insert(stateKey(static_cast<Category>(value)), categoryEnabled(static_cast<Category>(value)));

    // Only files that differ from the category default are stored: the file
    // then reads as "what I left out" (and which local jars I added), which is
    // exactly what the author wants to check before a release.
    QSet<QString> known;
    for (const auto& item : m_items)
        known.insert(item.relPath);
    QJsonObject files;
    for (auto it = m_overrides.cbegin(); it != m_overrides.cend(); ++it) {
        if (!known.contains(it.key()))
            continue;
        files.insert(it.key(), it.value());
    }

    QJsonObject expanded;
    for (auto it = m_expandedFolded.cbegin(); it != m_expandedFolded.cend(); ++it)
        expanded.insert(it.key(), it.value());

    QJsonObject block;
    block.insert(QStringLiteral("categories"), categories);
    block.insert(QStringLiteral("files"), files);
    block.insert(QStringLiteral("expanded"), expanded);
    block.insert(QStringLiteral("category"), m_savedCategory);
    block.insert(QStringLiteral("tab"), m_savedTab);
    block.insert(QStringLiteral("build"), m_build);

    // Keep the other instances' blocks: the author may publish from more than
    // one instance, and each has its own idea of what leaves it.
    QJsonObject instances = readJsonObject(path).value(QStringLiteral("instances")).toObject();
    instances.insert(instanceKey(m_gameRoot), block);

    QJsonObject root;
    root.insert(QStringLiteral("version"), 2);
    root.insert(QStringLiteral("instances"), instances);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

void BerryPublishPage::setCategoryEnabled(Category category, bool enabled)
{
    m_categoryEnabled.insert(static_cast<int>(category), enabled);
    for (auto& item : m_items) {
        if (item.category != category)
            continue;
        m_overrides.remove(item.relPath);
        if (!item.locked)
            item.selected = enabled;
    }
    saveState();
    populate();
    buildPreview();
}

void BerryPublishPage::showPreviewTab()
{
    if (!m_tabs)
        return;
    m_tabs->setCurrentIndex(2);
    buildPreview();
}

void BerryPublishPage::showTab(int index)
{
    record(QStringLiteral("tab%1").arg(index + 1));
    if (!m_tabs || m_tabs->count() == 0)
        return;
    m_tabs->setCurrentIndex(qBound(0, index, m_tabs->count() - 1));
    if (m_tabs->currentIndex() == 2)
        buildPreview();
    else if (m_tabs->currentIndex() == 3)
        refreshReleases();
}

void BerryPublishPage::captureBackups(const QString& path)
{
    m_shotFile = path;
    openBackups();
    m_shotFile.clear();
}

void BerryPublishPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 8, 0, 8);
    root->setSpacing(8);

    // The page is taller than the editor window on most screens. The action
    // bar and the log stay put; everything above them scrolls, so the file
    // table keeps a useful height instead of being squeezed to a few rows.
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    scroll->viewport()->setAutoFillBackground(false);
    auto* content = new QWidget(scroll);
    content->setAutoFillBackground(false);
    auto* body = new QVBoxLayout(content);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(10);
    scroll->setWidget(content);
    root->addWidget(scroll, 1);

    auto* intro = new QLabel(tr("«Сборка» сверху — это то, что ты правишь и публикуешь: живой пак (собирается из "
                                 "твоего инстанса) или готовый снапшот сборки. В снапшот моды, ресурспаки, шейдеры и "
                                 "конфиги ставятся напрямую кнопкой «Добавить мод/файл…», и игроки с сервером получают именно "
                                 "его. Твой инстанс остаётся личным. Версия пака поднимается сама при публикации клиента."),
                             this);
    intro->setWordWrap(true);
    intro->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    body->addWidget(intro);

    // Where the publish will write. A wrong PACKWIZ_DIR is the most common
    // reason publishing "does nothing", so it is visible without opening .env.
    auto* contextRow = new QHBoxLayout();
    contextRow->setSpacing(8);
    m_context = new QLabel(this);
    m_context->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Dim.name()));
    m_context->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_context->setText(m_packRoot.isEmpty()
                           ? tr("Пак не найден — проверь PACKWIZ_DIR в .env модуля разработчика")
                           : tr("Пак: %1").arg(QDir::toNativeSeparators(m_packRoot)));
    if (!m_gameRoot.isEmpty())
        m_context->setToolTip(tr("Инстанс: %1").arg(QDir::toNativeSeparators(m_gameRoot)));
    contextRow->addWidget(m_context, 1);

    auto* refresh = new QPushButton(tr("Обновить файлы"), this);
    refresh->setFixedHeight(30);
    refresh->setToolTip(tr("Перечитать файлы инстанса и пака, не закрывая редактор (F5)"));
    connect(refresh, &QPushButton::clicked, this, &BerryPublishPage::refreshAll);
    contextRow->addWidget(refresh);

    auto* packFolder = new QPushButton(tr("Папка сборки"), this);
    packFolder->setFixedHeight(30);
    packFolder->setToolTip(tr("Открыть папку выбранной сборки: живой пак или снапшот"));
    connect(packFolder, &QPushButton::clicked, this, [this] {
        if (!buildRoot().isEmpty())
            openPath(buildRoot());
    });
    contextRow->addWidget(packFolder);

    auto* instanceFolder = new QPushButton(tr("Папка инстанса"), this);
    instanceFolder->setFixedHeight(30);
    instanceFolder->setToolTip(tr("Открыть папку minecraft инстанса"));
    connect(instanceFolder, &QPushButton::clicked, this, [this] {
        if (!m_gameRoot.isEmpty())
            openPath(m_gameRoot);
    });
    contextRow->addWidget(instanceFolder);
    body->addLayout(contextRow);

    // What is being edited: the live pack or one frozen build snapshot. A
    // snapshot is a complete build of its own, so installing a mod here means
    // "put it into this build", and publishing sends exactly that state.
    auto* buildRow = new QHBoxLayout();
    buildRow->setSpacing(8);
    buildRow->addWidget(new QLabel(tr("Сборка:"), this));
    m_buildPick = new QComboBox(this);
    m_buildPick->setMinimumWidth(340);
    m_buildPick->setToolTip(tr("Что редактируется и что публикуется: живой пак или один из снапшотов"));
    buildRow->addWidget(m_buildPick, 1);
    m_addToBuild = new QPushButton(tr("Добавить мод/файл…"), this);
    m_addToBuild->setFixedHeight(30);
    m_addToBuild->setToolTip(tr("Скачать мод, ресурспак или шейдеры прямо в выбранную сборку"));
    connect(m_addToBuild, &QPushButton::clicked, this, &BerryPublishPage::addToBuild);
    buildRow->addWidget(m_addToBuild);
    body->addLayout(buildRow);

    m_buildNote = new QLabel(this);
    m_buildNote->setWordWrap(true);
    m_buildNote->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    body->addWidget(m_buildNote);

    connect(m_buildPick, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_buildsLoading || !m_buildPick)
            return;
        const QString name = m_buildPick->currentData().toString();
        if (name != m_build)
            selectBuild(name);
        else
            updateBuildBar();
    });
    refreshBuilds();

    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(buildFilesPage(), tr("Файлы"));
    m_tabs->addTab(buildClientsPage(), tr("Клиентские"));
    m_tabs->addTab(buildPreviewPage(), tr("Предпросмотр"));
    m_tabs->addTab(buildReleasesPage(), tr("Публикации"));
    m_tabs->addTab(buildServerPage(), tr("Сервер (SFTP)"));
    // Enough for ~18 file rows; the page itself scrolls when the window is
    // shorter, instead of shrinking this table to five rows.
    m_tabs->setMinimumHeight(560);
    m_tabs->setCurrentIndex(qBound(0, m_savedTab, m_tabs->count() - 1));
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_populating)
            return;
        m_savedTab = index;
        saveState();
    });
    body->addWidget(m_tabs, 1);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setStatus(tr("Готово. Отмечай файлы и смотри вкладку «Предпросмотр»."), theme::Dim);
    root->addWidget(m_status);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(500);
    m_log->setMaximumHeight(130);
    m_log->hide();
    root->addWidget(m_log);

    auto* publishHint = new QLabel(tr("«Опубликовать» отправляет сборку целиком: клиент и сервер. "
                                      "Только клиент или только сервер — кнопками на вкладке «Публикации»."),
                                   this);
    publishHint->setWordWrap(true);
    publishHint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    root->addWidget(publishHint);

    auto* footer = new QHBoxLayout();
    footer->setSpacing(8);
    m_backups = new QPushButton(tr("Бекапы"), this);
    m_backups->setFixedHeight(34);
    m_backups->setToolTip(tr("Снимки инстанса: создаются перед публикацией, можно сделать и вручную (Ctrl+B)"));
    connect(m_backups, &QPushButton::clicked, this, &BerryPublishPage::openBackups);
    footer->addWidget(m_backups);
    updateBackupsButton();

    m_snapshots = new QPushButton(tr("Снапшоты сборки"), this);
    m_snapshots->setFixedHeight(34);
    m_snapshots->setToolTip(tr("Снимки самой сборки: что получили игроки и сервер. "
                               "Можно сделать, скопировать и отправить снова — по сторонам отдельно"));
    connect(m_snapshots, &QPushButton::clicked, this, &BerryPublishPage::openSnapshots);
    footer->addWidget(m_snapshots);
    updateSnapshotsButton();

    auto* console = new QPushButton(tr("Консоль packwiz"), this);
    console->setFixedHeight(34);
    console->setToolTip(tr("Команды packwiz в папке выбранной сборки: скачать мод, обновить пак (Ctrl+`)"));
    connect(console, &QPushButton::clicked, this, &BerryPublishPage::showConsole);
    footer->addWidget(console);
    footer->addStretch(1);

    m_stop = new QPushButton(tr("Остановить"), this);
    m_stop->setFixedHeight(34);
    m_stop->setToolTip(tr("Прервать публикацию или заливку, не закрывая редактор (Ctrl+K)"));
    m_stop->hide();
    connect(m_stop, &QPushButton::clicked, this, &BerryPublishPage::stopRunning);
    footer->addWidget(m_stop);

    m_publish = new QPushButton(tr("Опубликовать"), this);
    m_publish->setObjectName(QStringLiteral("primary"));
    m_publish->setFixedHeight(34);
    m_publish->setMinimumWidth(230);
    footer->addWidget(m_publish);
    root->addLayout(footer);

    connect(m_category, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_populating)
            return;
        m_savedCategory = index;
        populate();
        saveState();
    });
    connect(m_search, &QLineEdit::textChanged, this, [this] { populate(); });
    // Folder headings keep their open/closed state across restarts and across
    // repopulating the tree, so a search or a filter does not lose the author's
    // place.
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* row) {
        if (m_populating || !row || row->parent())
            return;
        const QString key = row->data(0, Qt::UserRole + 1).toString();
        if (key.isEmpty())
            return;
        m_expandedFolded.insert(key, true);
        saveState();
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* row) {
        if (m_populating || !row || row->parent())
            return;
        const QString key = row->data(0, Qt::UserRole + 1).toString();
        if (key.isEmpty())
            return;
        m_expandedFolded.insert(key, false);
        saveState();
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* row, int column) {
        if (m_populating || column != 0 || !row)
            return;
        const int index = row->data(0, Qt::UserRole).toInt();
        if (index < 0) {
            // A folder heading: one tick covers every file inside it.
            setGroupSelected(row, row->checkState(0) == Qt::Checked);
            return;
        }
        if (index >= m_items.size())
            return;
        Item& item = m_items[index];
        if (item.locked)
            return;
        item.selected = row->checkState(0) == Qt::Checked;
        if (item.selected == defaultSelected(item))
            m_overrides.remove(item.relPath);
        else
            m_overrides.insert(item.relPath, item.selected);
        // Keep the folder tick in step with its children.
        if (QTreeWidgetItem* group = row->parent()) {
            int total = group->childCount();
            int chosen = 0;
            for (int i = 0; i < total; ++i)
                if (group->child(i)->checkState(0) == Qt::Checked)
                    ++chosen;
            m_populating = true;
            group->setCheckState(0, chosen == 0 ? Qt::Unchecked : chosen == total ? Qt::Checked : Qt::PartiallyChecked);
            m_populating = false;
        }
        saveState();
        refreshSummary();
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* row, QTreeWidgetItem*) { showDetails(row); });
    connect(m_all, &QPushButton::clicked, this, [this] { setCategorySelected(true); });
    connect(m_none, &QPushButton::clicked, this, [this] { setCategorySelected(false); });
    connect(m_confirm, &QCheckBox::toggled, this, [this] { refreshSummary(); });
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == 2)
            buildPreview();
        else if (index == 3)
            refreshReleases();
    });
    connect(m_publish, &QPushButton::clicked, this, &BerryPublishPage::publish);
}

QWidget* BerryPublishPage::buildFilesPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto* searchRow = new QHBoxLayout();
    searchRow->setSpacing(8);

    m_category = new QComboBox(page);
    m_category->setMinimumWidth(190);
    const QList<QPair<QString, Category>> sections = {
        { tr("Все файлы"), All },           { tr("Моды"), Mods },
        { tr("Ресурспаки"), ResourcePacks }, { tr("Шейдеры"), Shaders },
        { tr("Конфиги"), Configs },          { tr("Эмоции"), Emotes },
        { tr("Клиентские файлы"), ClientFiles },
    };
    for (const auto& [label, category] : sections) {
        m_category->addItem(label, static_cast<int>(category));
        m_category->setItemData(m_category->count() - 1, label, Qt::UserRole + 1);
    }
    if (m_savedCategory >= 0 && m_savedCategory < m_category->count())
        m_category->setCurrentIndex(m_savedCategory);
    searchRow->addWidget(m_category);

    m_search = new QLineEdit(page);
    m_search->setPlaceholderText(tr("Поиск по файлам… (Ctrl+F)"));
    m_search->setToolTip(tr("Ищет по имени, пути и источнику. Esc очищает поле"));
    m_search->setClearButtonEnabled(true);
    searchRow->addWidget(m_search, 1);
    layout->addLayout(searchRow);

    auto* pushRow = new QHBoxLayout();
    pushRow->setSpacing(12);
    auto* pushLabel = new QLabel(tr("Категории:"), page);
    pushLabel->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    pushRow->addWidget(pushLabel);
    auto* personal = new QCheckBox(tr("показать мои личные"), page);
    personal->setToolTip(tr("Конфиги из твоего инстанса, которых нет в сборке. Видны только здесь и никуда не уходят, "
                            "пока ты не отметишь их галочкой."));
    personal->setChecked(false);
    connect(personal, &QCheckBox::toggled, this, [this] {
        populate();
        buildPreview();
    });
    m_personal = personal;

    const QList<QPair<QString, Category>> switches = {
        { tr("моды"), Mods },           { tr("ресурспаки"), ResourcePacks },
        { tr("шейдеры"), Shaders },    { tr("конфиги"), Configs },
        { tr("эмоции"), Emotes },       { tr("клиентские"), ClientFiles },
    };
    for (const auto& [label, category] : switches) {
        auto* box = new QCheckBox(label, page);
        box->setChecked(categoryEnabled(category));
        box->setToolTip(tr("Что попадёт в обновление. Выбор запоминается и переживает перезапуск."));
        connect(box, &QCheckBox::toggled, this, [this, category](bool on) {
            if (m_populating)
                return;
            setCategoryEnabled(category, on);
        });
        m_categoryChecks.insert(static_cast<int>(category), box);
        pushRow->addWidget(box);
    }
    pushRow->addSpacing(10);
    pushRow->addWidget(personal);
    pushRow->addStretch(1);
    layout->addLayout(pushRow);

    auto* toolsRow = new QHBoxLayout();
    toolsRow->setSpacing(8);
    m_count = new QLabel(page);
    m_count->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    toolsRow->addWidget(m_count, 1);
    m_all = new QPushButton(tr("Выбрать всё"), page);
    m_none = new QPushButton(tr("Снять всё"), page);
    m_all->setToolTip(tr("Отметить все файлы текущей категории к публикации"));
    m_none->setToolTip(tr("Снять все файлы текущей категории: при публикации они удалятся из пака"));
    toolsRow->addWidget(m_all);
    toolsRow->addWidget(m_none);
    layout->addLayout(toolsRow);

    m_tree = new QTreeWidget(page);
    m_tree->setColumnCount(5);
    m_tree->setHeaderLabels({ tr("Файл"), tr("Куда"), tr("Источник"), tr("Размер / сторона"), tr("Путь") });
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // Every column is draggable: the author resizes the table to whatever he
    // is looking at instead of living with fixed proportions.
    m_tree->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_tree->header()->setStretchLastSection(true);
    m_tree->header()->resizeSection(0, 300);
    m_tree->header()->resizeSection(1, 150);
    m_tree->header()->resizeSection(2, 140);
    m_tree->header()->resizeSection(3, 110);
    m_tree->setMinimumHeight(360);
    m_tree->setToolTip(tr("Space отмечает текущий файл. Правый клик — открыть папку или скопировать путь"));
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    // Space is the keyboard version of clicking the tick. Parented to the tree
    // so typing a space in the search field stays a space.
    auto* space = new QShortcut(shortcuts::key(QStringLiteral("space")), m_tree);
    space->setContext(Qt::WidgetShortcut);
    connect(space, &QShortcut::activated, this, &BerryPublishPage::toggleCurrentRow);
    connect(m_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& point) {
        QTreeWidgetItem* row = m_tree->itemAt(point);
        const int index = row ? row->data(0, Qt::UserRole).toInt() : -1;
        const bool known = index >= 0 && index < m_items.size();

        QMenu menu(m_tree);
        QAction* toggle = nullptr;
        if (known && !m_items[index].locked)
            toggle = menu.addAction(m_items[index].selected ? tr("Снять отметку") : tr("Отметить к публикации"));
        if (known) {
            if (toggle)
                menu.addSeparator();
            menu.addAction(tr("Открыть папку файла"));
            menu.addAction(tr("Скопировать путь"));
        }
        // Only a snapshot is edited in place; the live pack is rebuilt from the
        // instance, so removing a file there would be undone by the next push.
        QAction* removeFile = nullptr;
        if (known && !m_build.isEmpty() && !m_publishing)
            removeFile = menu.addAction(tr("Убрать из снапшота"));
        if (menu.isEmpty())
            return;
        QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(point));
        if (!chosen)
            return;
        if (chosen == toggle && row) {
            m_tree->setCurrentItem(row);
            toggleCurrentRow();
            return;
        }
        if (chosen == removeFile && known) {
            removeFromBuild(index);
            return;
        }
        if (!known)
            return;
        const Item& item = m_items[index];
        if (chosen->text() == tr("Скопировать путь")) {
            QApplication::clipboard()->setText(item.relPath);
            setStatus(tr("Путь скопирован: %1").arg(item.relPath), theme::Muted);
            return;
        }
        // The pack holds what players get; the instance holds the author's own
        // copy. Open whichever of the two actually has the file.
        const QString inPack = QDir(buildRoot()).filePath(item.relPath);
        const QString inInstance = QDir(m_gameRoot).filePath(item.relPath);
        const QString filePath = QFileInfo::exists(inPack) ? inPack : inInstance;
        if (!QFileInfo::exists(filePath)) {
            setStatus(tr("Файла нет на диске: %1").arg(QDir::toNativeSeparators(filePath)), theme::Warn);
            return;
        }
        openPath(QFileInfo(filePath).absolutePath());
    });

    // The file list and the notes under it share one handle: the author drags
    // it up when he needs more rows and down when a long hint matters.
    auto* splitter = new QSplitter(Qt::Vertical, page);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(m_tree);

    auto* bottom = new QWidget(splitter);
    auto* bottomLayout = new QVBoxLayout(bottom);
    bottomLayout->setContentsMargins(0, 6, 0, 0);
    bottomLayout->setSpacing(6);

    m_details = new QLabel(bottom);
    m_details->setWordWrap(true);
    m_details->setTextFormat(Qt::RichText);
    m_details->setMinimumHeight(30);
    m_details->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    bottomLayout->addWidget(m_details);

    m_hint = new QLabel(bottom);
    m_hint->setWordWrap(true);
    m_hint->hide();
    bottomLayout->addWidget(m_hint);

    m_confirm = new QCheckBox(tr("Понимаю: снятые моды исчезнут у всех игроков"), bottom);
    m_confirm->hide();
    bottomLayout->addWidget(m_confirm);

    splitter->addWidget(bottom);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setSizes({ 560, 120 });
    layout->addWidget(splitter, 1);

    return page;
}

QWidget* BerryPublishPage::buildClientsPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto* intro = new QLabel(tr("Что игроки могут включать у себя сами. Список хранится в паке (berry-clients.json): "
                                "добавил мод — он появился у всех после обновления, убрал — исчез из настроек. "
                                "«Вкл по умолчанию» — с каким состоянием мод приходит игроку; если он его переключит, "
                                "выбор игрока больше не перетирается."),
                             page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* pickRow = new QHBoxLayout();
    pickRow->setSpacing(8);
    m_clientModPick = new QComboBox(page);
    m_clientModPick->setMinimumWidth(320);
    pickRow->addWidget(m_clientModPick, 1);
    auto* add = new QPushButton(tr("Добавить из пака"), page);
    auto* remove = new QPushButton(tr("Убрать"), page);
    auto* save = new QPushButton(tr("Сохранить в пак"), page);
    save->setObjectName(QStringLiteral("primary"));
    save->setToolTip(tr("Записать berry-clients.json в пак с новой ревизией; игроки получат его при обновлении сборки"));
    pickRow->addWidget(add);
    pickRow->addWidget(remove);
    pickRow->addStretch(1);
    pickRow->addWidget(save);
    layout->addLayout(pickRow);

    m_clientMods = new QTreeWidget(page);
    m_clientMods->setColumnCount(3);
    m_clientMods->setHeaderLabels({ tr("Мод"), tr("Jar / префикс"), tr("Вкл по умолчанию") });
    m_clientMods->setRootIsDecorated(false);
    m_clientMods->setAlternatingRowColors(true);
    m_clientMods->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                                  QAbstractItemView::SelectedClicked);
    m_clientMods->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_clientMods->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_clientMods->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    layout->addWidget(m_clientMods, 1);

    auto* defaults = new QHBoxLayout();
    defaults->setSpacing(14);
    m_packsDefault = new QCheckBox(tr("Ресурспаки включены у новых игроков"), page);
    m_shadersDefault = new QCheckBox(tr("Шейдеры включены у новых игроков"), page);
    defaults->addWidget(m_packsDefault);
    defaults->addWidget(m_shadersDefault);
    defaults->addStretch(1);
    layout->addLayout(defaults);

    auto* optionsLabel = new QLabel(tr("Опции игроков (options.txt). Принудительная строка применяется один раз — "
                                        "при новой ревизии сборки; остальные строки и последующие правки игрока не трогаются. "
                                        "Без галочки строка только документирует значение и ничего не меняет."),
                                     page);
    optionsLabel->setWordWrap(true);
    layout->addWidget(optionsLabel);

    auto* optionButtons = new QHBoxLayout();
    auto* addOption = new QPushButton(tr("Добавить строку"), page);
    auto* removeOption = new QPushButton(tr("Убрать строку"), page);
    optionButtons->addWidget(addOption);
    optionButtons->addWidget(removeOption);
    optionButtons->addStretch(1);
    layout->addLayout(optionButtons);

    m_clientOptions = new QTreeWidget(page);
    m_clientOptions->setColumnCount(3);
    m_clientOptions->setHeaderLabels({ tr("Ключ"), tr("Значение"), tr("Принудительно") });
    m_clientOptions->setRootIsDecorated(false);
    m_clientOptions->setAlternatingRowColors(true);
    m_clientOptions->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                                     QAbstractItemView::SelectedClicked);
    m_clientOptions->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_clientOptions->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_clientOptions->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    layout->addWidget(m_clientOptions, 1);

    m_clientStatus = new QLabel(tr("Загрузка…"), page);
    m_clientStatus->setWordWrap(true);
    m_clientStatus->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(m_clientStatus);

    connect(add, &QPushButton::clicked, this, &BerryPublishPage::addClientMod);
    connect(remove, &QPushButton::clicked, this, &BerryPublishPage::removeClientMod);
    connect(save, &QPushButton::clicked, this, &BerryPublishPage::saveClients);
    connect(addOption, &QPushButton::clicked, this, &BerryPublishPage::addClientOption);
    connect(removeOption, &QPushButton::clicked, this, &BerryPublishPage::removeClientOption);

    loadClients();
    return page;
}

void BerryPublishPage::addClientMod()
{
    if (!m_clientMods || !m_clientModPick)
        return;
    const QString prefix = m_clientModPick->currentData().toString();
    const QString label = m_clientModPick->currentText();
    if (prefix.isEmpty())
        return;

    auto* row = new QTreeWidgetItem(m_clientMods);
    row->setText(0, label);
    row->setText(1, prefix);
    row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
    row->setCheckState(2, Qt::Checked);
    m_clientMods->setCurrentItem(row);
    if (m_clientStatus)
        m_clientStatus->setText(tr("Добавлено: %1. Нажми «Сохранить в пак», чтобы это ушло игрокам.").arg(label));
}

void BerryPublishPage::removeClientMod()
{
    if (!m_clientMods)
        return;
    delete m_clientMods->currentItem();
}

void BerryPublishPage::addClientOption()
{
    if (!m_clientOptions)
        return;
    auto* row = new QTreeWidgetItem(m_clientOptions);
    row->setText(0, QStringLiteral("ключ"));
    row->setText(1, QStringLiteral("значение"));
    row->setFlags(row->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
    row->setCheckState(2, Qt::Unchecked);
    m_clientOptions->setCurrentItem(row);
    m_clientOptions->editItem(row, 0);
}

void BerryPublishPage::removeClientOption()
{
    if (!m_clientOptions)
        return;
    delete m_clientOptions->currentItem();
}

void BerryPublishPage::loadClients()
{
    if (!m_clientMods || !m_clientOptions)
        return;

    const QString path = buildRoot().isEmpty() ? QString()
                                               : QDir(buildRoot()).filePath(QStringLiteral("berry-clients.json"));
    const QJsonObject root = readJsonObject(path);

    m_clientMods->clear();
    for (const auto& value : root.value(QStringLiteral("mods")).toArray()) {
        const QJsonObject item = value.toObject();
        QStringList prefixes;
        for (const auto& prefix : item.value(QStringLiteral("prefixes")).toArray())
            prefixes.append(prefix.toString());
        if (prefixes.isEmpty())
            prefixes.append(item.value(QStringLiteral("key")).toString());
        auto* row = new QTreeWidgetItem(m_clientMods);
        row->setText(0, item.value(QStringLiteral("label")).toString(item.value(QStringLiteral("key")).toString()));
        row->setText(1, prefixes.join(QStringLiteral(", ")));
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
        row->setCheckState(2, item.value(QStringLiteral("default")).toBool(true) ? Qt::Checked : Qt::Unchecked);
    }

    m_clientOptions->clear();
    for (const auto& value : root.value(QStringLiteral("options")).toArray()) {
        const QJsonObject item = value.toObject();
        auto* row = new QTreeWidgetItem(m_clientOptions);
        row->setText(0, item.value(QStringLiteral("key")).toString());
        row->setText(1, item.value(QStringLiteral("value")).toString());
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
        row->setCheckState(2, item.value(QStringLiteral("force")).toBool() ? Qt::Checked : Qt::Unchecked);
    }

    if (m_packsDefault)
        m_packsDefault->setChecked(root.value(QStringLiteral("packs")).toObject().value(QStringLiteral("default")).toBool(true));
    if (m_shadersDefault)
        m_shadersDefault->setChecked(root.value(QStringLiteral("shaders")).toObject().value(QStringLiteral("default")).toBool(false));

    // Jars the pack ships, minus the ones already listed here.
    if (m_clientModPick) {
        m_clientModPick->clear();
        QSet<QString> known;
        for (int i = 0; i < m_clientMods->topLevelItemCount(); ++i)
            for (const QString& prefix : m_clientMods->topLevelItem(i)->text(1).split(QLatin1Char(','), Qt::SkipEmptyParts))
                known.insert(slug(prefix));

        QStringList jars;
        const QDir modsDir(QDir(buildRoot()).filePath(QStringLiteral("mods")));
        for (const QString& name : modsDir.entryList({ QStringLiteral("*.jar") }, QDir::Files, QDir::Name))
            jars.append(name);
        for (const QString& name : modsDir.entryList({ QStringLiteral("*.pw.toml") }, QDir::Files, QDir::Name)) {
            QFile meta(modsDir.filePath(name));
            if (!meta.open(QIODevice::ReadOnly))
                continue;
            const QString filename = field(QString::fromUtf8(meta.readAll()), QStringLiteral("filename"));
            if (!filename.isEmpty())
                jars.append(filename);
        }

        for (const QString& jar : jars) {
            const QString base = QFileInfo(jar).completeBaseName();
            const QString prefix = base.split(QLatin1Char('-')).first().trimmed();
            if (prefix.isEmpty() || known.contains(slug(prefix)))
                continue;
            m_clientModPick->addItem(base, prefix);
        }
    }

    const int revision = root.value(QStringLiteral("revision")).toInt(0);
    if (m_clientStatus)
        m_clientStatus->setText(path.isEmpty() || !QFileInfo::exists(path)
                                    ? tr("berry-clients.json в паке нет — сохранение создаст его.")
                                    : tr("Из пака: модов %1, управляемых строк %2, ревизия %3")
                                          .arg(m_clientMods->topLevelItemCount())
                                          .arg(m_clientOptions->topLevelItemCount())
                                          .arg(revision));
}

void BerryPublishPage::saveClients()
{
    if (!m_clientMods || !m_clientOptions)
        return;
    const QString packToml = buildRoot().isEmpty() ? QString()
                                                  : QDir(buildRoot()).filePath(QStringLiteral("pack.toml"));
    if (!QFileInfo::exists(packToml)) {
        if (m_clientStatus)
            m_clientStatus->setText(tr("Пак не найден — проверь PACKWIZ_DIR в .env модуля разработчика"));
        return;
    }

    const QString path = QDir(buildRoot()).filePath(QStringLiteral("berry-clients.json"));
    const QJsonObject previous = readJsonObject(path);

    // Keep what the author cannot edit here (download url, hash, file name), so
    // re-saving the list does not turn a downloadable mod into a bare name.
    QHash<QString, QJsonObject> known;
    for (const auto& value : previous.value(QStringLiteral("mods")).toArray()) {
        const QJsonObject item = value.toObject();
        known.insert(item.value(QStringLiteral("key")).toString(), item);
    }

    QJsonArray mods;
    for (int row = 0; row < m_clientMods->topLevelItemCount(); ++row) {
        QTreeWidgetItem* item = m_clientMods->topLevelItem(row);
        const QString label = item->text(0).trimmed();
        QStringList prefixes;
        for (const QString& prefix : item->text(1).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString clean = prefix.trimmed();
            if (!clean.isEmpty())
                prefixes.append(clean);
        }
        if (label.isEmpty() || prefixes.isEmpty())
            continue;

        QJsonObject entry = known.value(slug(prefixes.first()));
        entry.insert(QStringLiteral("key"), slug(prefixes.first()));
        entry.insert(QStringLiteral("label"), label);
        entry.insert(QStringLiteral("prefixes"), QJsonArray::fromStringList(prefixes));
        entry.insert(QStringLiteral("default"), item->checkState(2) == Qt::Checked);
        if (!entry.contains(QStringLiteral("hint")))
            entry.insert(QStringLiteral("hint"), QString());
        mods.append(entry);
    }

    QJsonArray options;
    for (int row = 0; row < m_clientOptions->topLevelItemCount(); ++row) {
        QTreeWidgetItem* item = m_clientOptions->topLevelItem(row);
        const QString key = item->text(0).trimmed();
        if (key.isEmpty())
            continue;
        options.append(QJsonObject{ { QStringLiteral("key"), key },
                                    { QStringLiteral("value"), item->text(1).trimmed() },
                                    { QStringLiteral("force"), item->checkState(2) == Qt::Checked } });
    }

    const int revision = previous.value(QStringLiteral("revision")).toInt(0) + 1;

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("revision"), revision);
    root.insert(QStringLiteral("mods"), mods);
    root.insert(QStringLiteral("packs"), QJsonObject{ { QStringLiteral("default"), m_packsDefault && m_packsDefault->isChecked() } });
    root.insert(QStringLiteral("shaders"),
                QJsonObject{ { QStringLiteral("default"), m_shadersDefault && m_shadersDefault->isChecked() } });
    root.insert(QStringLiteral("options"), options);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (m_clientStatus)
            m_clientStatus->setText(tr("Не удалось записать %1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (m_clientStatus)
            m_clientStatus->setText(tr("Не удалось сохранить berry-clients.json"));
        return;
    }

    if (m_clientStatus)
        m_clientStatus->setText(tr("Сохранено: модов %1, строк %2, ревизия %3. Опубликуй сборку — изменения уйдут игрокам.")
                                     .arg(mods.size())
                                     .arg(options.size())
                                     .arg(revision));
}

QWidget* BerryPublishPage::buildPreviewPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    m_previewSummary = new QLabel(page);
    m_previewSummary->setTextFormat(Qt::RichText);
    m_previewSummary->setWordWrap(true);
    layout->addWidget(m_previewSummary);

    m_preview = new QTreeWidget(page);
    m_preview->setColumnCount(4);
    m_preview->setHeaderLabels({ tr("Действие"), tr("Файл"), tr("Куда"), tr("Объём") });
    m_preview->setRootIsDecorated(false);
    m_preview->setUniformRowHeights(true);
    m_preview->setAlternatingRowColors(true);
    m_preview->setSelectionMode(QAbstractItemView::SingleSelection);
    m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_preview->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_preview->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_preview->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    layout->addWidget(m_preview, 1);

    m_previewHint = new QLabel(page);
    m_previewHint->setWordWrap(true);
    layout->addWidget(m_previewHint);

    return page;
}

QWidget* BerryPublishPage::buildServerPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    auto* intro = new QLabel(tr("Заливка идёт внутри публикации: push.py обновляет jar мода в mods/ на сервере "
                                "и убирает те, которых в паке больше нет. Здесь видно, с чем именно пойдёт заливка; "
                                "кнопка проверки не отправляет ничего."),
                             page);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    const QString skip = envValue(m_devToolsDir, QStringLiteral("SFTP_SKIP")).trimmed();
    const QString host = envValue(m_devToolsDir, QStringLiteral("SFTP_HOST")).trimmed();
    const QString port = envValue(m_devToolsDir, QStringLiteral("SFTP_PORT")).trimmed();
    const QString user = envValue(m_devToolsDir, QStringLiteral("SFTP_USER")).trimmed();
    const QString password = envValue(m_devToolsDir, QStringLiteral("SFTP_PASSWORD"));

    const QList<QPair<QString, QString>> rows{
        { tr("Хост"), host.isEmpty() ? tr("не задан") : host },
        { tr("Порт"), port.isEmpty() ? QStringLiteral("22") : port },
        { tr("Пользователь"), user.isEmpty() ? tr("не задан") : user },
        { tr("Пароль"), password.isEmpty() ? tr("не задан") : tr("задан") },
        { tr("Заливка"), skip == QLatin1String("1") ? tr("выключена (SFTP_SKIP=1)") : tr("включена") },
    };

    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(20);
    grid->setVerticalSpacing(8);
    int row = 0;
    for (const auto& [label, value] : rows) {
        auto* name = new QLabel(label, page);
        name->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Dim.name()));
        auto* text = new QLabel(value, page);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        grid->addWidget(name, row, 0);
        grid->addWidget(text, row, 1);
        ++row;
    }
    grid->setColumnStretch(2, 1);
    layout->addLayout(grid);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(8);
    auto* check = new QPushButton(tr("Проверить настройки"), page);
    check->setToolTip(tr("Читает .env модуля и ищет Python. На сервер ничего не отправляет."));
    auto* openEnv = new QPushButton(tr("Открыть .env"), page);
    buttons->addWidget(check);
    buttons->addWidget(openEnv);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    m_serverStatus = new QLabel(page);
    m_serverStatus->setWordWrap(true);
    m_serverStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_serverStatus);
    layout->addStretch(1);

    connect(openEnv, &QPushButton::clicked, this, [this] {
        const QString path = QDir(m_devToolsDir).filePath(QStringLiteral(".env"));
        if (QFileInfo::exists(path)) {
            openPath(path);
            return;
        }
        if (m_serverStatus)
            m_serverStatus->setText(tr("Нет файла .env: %1").arg(QDir::toNativeSeparators(path)));
    });

    connect(check, &QPushButton::clicked, this, [this] {
        QStringList problems;
        if (m_devToolsDir.isEmpty())
            problems << tr("папка модуля не найдена (нет push.ps1)");
        if (m_devToolsDir.isEmpty() || !QFileInfo::exists(QDir(m_devToolsDir).filePath(QStringLiteral(".env"))))
            problems << tr("нет файла .env");

        const bool upload = envValue(m_devToolsDir, QStringLiteral("SFTP_SKIP")).trimmed() != QLatin1String("1");
        if (upload) {
            const QStringList required{ QStringLiteral("SFTP_HOST"), QStringLiteral("SFTP_USER"),
                                        QStringLiteral("SFTP_PASSWORD") };
            for (const QString& key : required) {
                if (envValue(m_devToolsDir, key).trimmed().isEmpty())
                    problems << tr("не задан %1").arg(key);
            }
        }

        const QString configured = envValue(m_devToolsDir, QStringLiteral("BERRY_PYTHON")).trimmed();
        const QString python =
            configured.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("python")) : configured;
        if (python.isEmpty())
            problems << tr("Python не найден (BERRY_PYTHON или PATH)");

        if (!m_serverStatus)
            return;
        if (problems.isEmpty())
            m_serverStatus->setText(tr("Настройки на месте: адрес, пользователь, пароль и Python найдены. "
                                       "Заливка пойдёт внутри публикации."));
        else
            m_serverStatus->setText(tr("Проверь: %1.").arg(problems.join(QStringLiteral("; "))));
    });

    return page;
}

QWidget* BerryPublishPage::buildReleasesPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto* intro = new QLabel(tr("Публикация идёт в две стороны, и у каждой свой список. Сервер получает jar-ы пака "
                                "по SFTP, клиенты — пак и архивы новой установки. Снимок каждой стороны пишется "
                                "отдельно, поэтому сервер можно обновить не трогая пак, а пак — не трогая сервер."),
                             page);
    intro->setWordWrap(true);
    intro->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(intro);

    // What is live right now: the pack's version and commit, when each side was
    // last published, and whether the pack has moved on since.
    m_releaseCurrent = new QLabel(page);
    m_releaseCurrent->setTextFormat(Qt::RichText);
    m_releaseCurrent->setWordWrap(true);
    m_releaseCurrent->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_releaseCurrent);

    auto* lists = new QHBoxLayout();
    lists->setSpacing(12);
    auto makeColumn = [&](const QString& title, const QString& hint, QTreeWidget** out) {
        auto* column = new QVBoxLayout();
        column->setSpacing(4);
        auto* head = new QLabel(title, page);
        QFont font = head->font();
        font.setBold(true);
        head->setFont(font);
        column->addWidget(head);
        auto* note = new QLabel(hint, page);
        note->setWordWrap(true);
        note->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Dim.name()));
        column->addWidget(note);

        auto* tree = new QTreeWidget(page);
        tree->setColumnCount(4);
        tree->setHeaderLabels({ tr("Когда"), tr("Сборка"), tr("Коммит"), tr("Что ушло") });
        tree->setRootIsDecorated(false);
        tree->setUniformRowHeights(true);
        tree->setAlternatingRowColors(true);
        tree->setSelectionMode(QAbstractItemView::SingleSelection);
        tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        tree->header()->setStretchLastSection(true);
        column->addWidget(tree, 1);
        *out = tree;
        lists->addLayout(column, 1);
    };

    makeColumn(tr("Сервер"), tr("Jar-ы пака в mods/ сервера по SFTP."), &m_releaseServer);
    makeColumn(tr("Клиент"), tr("Пак: обновление игроков. Архивы launcher/ — для ручной установки."), &m_releaseClient);
    layout->addLayout(lists, 1);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(8);
    auto* refresh = new QPushButton(tr("Обновить список"), page);
    refresh->setToolTip(tr("Перечитать историю публикаций и состояние пака (F5)"));
    m_releaseHistory = new QPushButton(tr("История"), page);
    m_releaseHistory->setToolTip(tr("Открыть publish-history.json: все снимки обеих сторон"));
    connect(m_releaseHistory, &QPushButton::clicked, this, [this] {
        const QString path = QDir(m_devToolsDir).filePath(QStringLiteral("publish-history.json"));
        if (QFileInfo::exists(path)) {
            openPath(path);
            return;
        }
        if (!m_devToolsDir.isEmpty()) {
            setStatus(tr("Снимков ещё нет: файл появится после первой публикации."), theme::Muted);
            openPath(m_devToolsDir);
        }
    });
    m_pushServer = new QPushButton(tr("Опубликовать сервер"), page);
    m_pushServer->setToolTip(tr("Загрузить jar-ы пака на сервер по SFTP. Пак, клиенты и версия не меняются."));
    m_pushClient = new QPushButton(tr("Опубликовать клиент"), page);
    m_pushClient->setObjectName(QStringLiteral("primary"));
    m_pushClient->setToolTip(tr("Пересобрать пак и архивы, поднять версию и отправить коммит. Сервер не трогается."));
    buttons->addWidget(refresh);
    buttons->addWidget(m_releaseHistory);
    buttons->addStretch(1);
    buttons->addWidget(m_pushServer);
    buttons->addWidget(m_pushClient);
    layout->addLayout(buttons);

    // A row is a snapshot of one side: double-click copies what it says, which
    // is what goes into the release note.
    const auto copyRow = [this](QTreeWidgetItem* row) {
        if (!row)
            return;
        const QString text = tr("%1 · сборка %2 · коммит %3").arg(row->text(0), row->text(1), row->text(2));
        QApplication::clipboard()->setText(text);
        setStatus(tr("Скопировано: %1").arg(text), theme::Muted);
    };
    connect(m_releaseServer, &QTreeWidget::itemDoubleClicked, this,
            [copyRow](QTreeWidgetItem* row, int) { copyRow(row); });
    connect(m_releaseClient, &QTreeWidget::itemDoubleClicked, this,
            [copyRow](QTreeWidgetItem* row, int) { copyRow(row); });

    m_releaseStatus = new QLabel(page);
    m_releaseStatus->setWordWrap(true);
    m_releaseStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_releaseStatus->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Dim.name()));
    layout->addWidget(m_releaseStatus);

    connect(refresh, &QPushButton::clicked, this, &BerryPublishPage::refreshReleases);
    connect(m_pushServer, &QPushButton::clicked, this, [this] { pushSide(QStringLiteral("server")); });
    connect(m_pushClient, &QPushButton::clicked, this, [this] { pushSide(QStringLiteral("client")); });

    refreshReleases();
    return page;
}

void BerryPublishPage::refreshReleases()
{
    if (!m_releaseCurrent || !m_releaseServer || !m_releaseClient)
        return;

    const QDir dir(m_devToolsDir);
    const QString historyPath = dir.filePath(QStringLiteral("publish-history.json"));
    QJsonArray entries = readJsonObject(historyPath).value(QStringLiteral("entries")).toArray();

    // Builds published before the history file existed still belong in the
    // list: a backup marked published names the pack version and commit the
    // players run. Those were client publishes by definition.
    const bool hasClient = std::any_of(entries.cbegin(), entries.cend(), [](const QJsonValue& value) {
        return value.toObject().value(QStringLiteral("side")).toString() == QLatin1String("client");
    });
    if (!hasClient && !m_devToolsDir.isEmpty()) {
        for (const BackupEntry& backup : readBackups(QDir(backupsDir()))) {
            if (!backup.meta.value(QStringLiteral("published")).toBool())
                continue;
            QJsonObject item;
            item.insert(QStringLiteral("time"), backup.meta.value(QStringLiteral("publishedAt"))
                                                  .toString(backup.meta.value(QStringLiteral("time")).toString()));
            item.insert(QStringLiteral("side"), QStringLiteral("client"));
            item.insert(QStringLiteral("version"), backup.meta.value(QStringLiteral("packVersion")).toString());
            item.insert(QStringLiteral("commit"), backup.meta.value(QStringLiteral("packCommit")).toString());
            entries.append(item);
        }
    }

    auto fill = [&](QTreeWidget* tree, const QString& side) {
        tree->clear();
        for (const QJsonValue& value : entries) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("side")).toString() != side)
                continue;

            QString summary;
            if (side == QLatin1String("server")) {
                const int jars = item.value(QStringLiteral("jars")).toInt();
                const int removed = item.value(QStringLiteral("removed")).toInt();
                summary = jars == 0 && removed == 0
                              ? tr("без изменений")
                              : tr("jar: %1 · удалено: %2").arg(jars).arg(removed);
            } else {
                const int files = item.value(QStringLiteral("files")).toInt();
                qint64 bytes = 0;
                const QJsonObject archives = item.value(QStringLiteral("archives")).toObject();
                for (auto it = archives.begin(); it != archives.end(); ++it)
                    bytes += static_cast<qint64>(it.value().toDouble());
                QStringList parts;
                parts << (files > 0 ? tr("%1 файлов").arg(files) : tr("весь пак"));
                if (bytes > 0)
                    parts << humanSize(bytes);
                summary = parts.join(QStringLiteral(" · "));
            }

            auto* row = new QTreeWidgetItem(tree);
            const QString version = item.value(QStringLiteral("version")).toString();
            const QString commit = item.value(QStringLiteral("commit")).toString();
            row->setText(0, item.value(QStringLiteral("time")).toString());
            row->setText(1, version.isEmpty() ? QStringLiteral("—") : version);
            row->setText(2, commit.isEmpty() ? QStringLiteral("—") : commit);
            row->setText(3, summary);
            const QString instance = item.value(QStringLiteral("instance")).toString();
            for (int column = 0; column < 4; ++column) {
                row->setToolTip(column, instance.isEmpty() ? tr("Инстанс не записан") : instance);
            }
            if (tree->topLevelItemCount() == 1) {
                QFont font = row->font(0);
                font.setBold(true);
                row->setFont(0, font);
            }
        }
        tree->setEnabled(tree->topLevelItemCount() > 0);
    };

    fill(m_releaseServer, QStringLiteral("server"));
    fill(m_releaseClient, QStringLiteral("client"));

    const QString packToml = QDir(m_packRoot).filePath(QStringLiteral("pack.toml"));
    QString version;
    QFile packFile(packToml);
    if (packFile.open(QIODevice::ReadOnly))
        version = field(QString::fromUtf8(packFile.readAll()), QStringLiteral("version"));
    const QString commit = gitOutput(m_packRoot, { QStringLiteral("rev-parse"), QStringLiteral("--short"),
                                                   QStringLiteral("HEAD") });
    const QString dirty = gitOutput(m_packRoot, { QStringLiteral("status"), QStringLiteral("--porcelain") });
    const int changed = dirty.split(QLatin1Char('\n'), Qt::SkipEmptyParts).size();
    const QString ahead = gitOutput(m_packRoot, { QStringLiteral("rev-list"), QStringLiteral("--count"),
                                                  QStringLiteral("origin/main..HEAD") });

    auto lastFor = [&](const QString& side) {
        for (const QJsonValue& value : entries) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("side")).toString() == side)
                return item;
        }
        return QJsonObject();
    };
    const QJsonObject lastClient = lastFor(QStringLiteral("client"));
    const QJsonObject lastServer = lastFor(QStringLiteral("server"));

    QStringList lines;
    lines << tr("<b>Текущая сборка: %1</b> · коммит %2")
                 .arg(version.isEmpty() ? tr("версия не указана") : version.toHtmlEscaped(),
                      commit.isEmpty() ? QStringLiteral("—") : commit.toHtmlEscaped());
    if (!ahead.isEmpty()) {
        lines << (ahead == QLatin1String("0")
                      ? tr("Пак отправлен в origin: игроки получают этот коммит при обновлении.")
                      : tr("Пак впереди origin на %1 коммитов: клиент ещё не получил их.").arg(ahead));
    }
    lines << tr("Последняя публикация клиента: %1")
                 .arg(lastClient.isEmpty() ? tr("ещё не было")
                                           : lastClient.value(QStringLiteral("time")).toString().toHtmlEscaped());
    lines << tr("Последняя заливка на сервер: %1")
                 .arg(lastServer.isEmpty() ? tr("ещё не было")
                                           : lastServer.value(QStringLiteral("time")).toString().toHtmlEscaped());

    QStringList archives;
    for (const QString& name : { QStringLiteral("instance.zip"), QStringLiteral("configs.zip") }) {
        const QFileInfo info(QDir(m_packRoot).filePath(QStringLiteral("launcher/") + name));
        if (info.isFile())
            archives << tr("%1 — %2").arg(name, humanSize(info.size()));
    }
    if (!archives.isEmpty())
        lines << tr("Архивы новой установки: %1").arg(archives.join(QStringLiteral(", ")));
    if (changed > 0) {
        lines << QStringLiteral("<span style=\"color:%1\">%2</span>")
                     .arg(theme::Warn.name(),
                          tr("В паке %1 изменений с прошлой публикации клиента — их заберёт следующая.")
                              .arg(changed));
    }
    m_releaseCurrent->setText(lines.join(QStringLiteral("<br>")));

    const bool ready = !m_devToolsDir.isEmpty() && !m_packRoot.isEmpty() && QFileInfo::exists(packToml);
    if (m_pushServer)
        m_pushServer->setEnabled(ready && !m_publishing);
    if (m_pushClient)
        m_pushClient->setEnabled(ready && !m_publishing);
    if (m_releaseStatus) {
        const int serverCount = m_releaseServer->topLevelItemCount();
        const int clientCount = m_releaseClient->topLevelItemCount();
        if (!ready)
            m_releaseStatus->setText(tr("Модуль или пак не найдены: публиковать некуда."));
        else if (serverCount == 0 && clientCount == 0)
            m_releaseStatus->setText(tr("Снимков ещё нет: каждая публикация добавит запись своей стороне. "
                                        "История: %1")
                                         .arg(QDir::toNativeSeparators(historyPath)));
        else
            m_releaseStatus->setText(tr("История публикаций: %1 · серверных снимков: %2, клиентских: %3")
                                         .arg(QDir::toNativeSeparators(historyPath))
                                         .arg(serverCount)
                                         .arg(clientCount));
    }
}

void BerryPublishPage::pushSide(const QString& side)
{
    if (m_devToolsDir.isEmpty()) {
        setStatus(tr("Модуль разработчика не установлен."), theme::Warn);
        return;
    }
    if (m_publishing)
        return;
    if (!m_build.isEmpty()) {
        pushSnapshot(m_build, side);
        return;
    }
    if (m_packRoot.isEmpty() || !QFileInfo::exists(QDir(m_packRoot).filePath(QStringLiteral("pack.toml")))) {
        setStatus(tr("Пак не найден: проверь PACKWIZ_DIR в .env модуля разработчика."), theme::Err);
        return;
    }

    if (side == QLatin1String("client")) {
        // The client side rewrites pack files out of the instance, so the same
        // rule as a full publish applies: not while the game holds them open.
        if (m_instance && m_instance->isRunning()) {
            setStatus(tr("Закрой Minecraft: файлы сборки нельзя менять на ходу."), theme::Warn);
            return;
        }
        if (!writeSelection()) {
            setStatus(tr("Не удалось сохранить выбор. Проверь папку модуля разработчика."), theme::Err);
            return;
        }
        runScript({ QStringLiteral("-Selection"), QDir::toNativeSeparators(m_selectionPath),
                    QStringLiteral("-Side"), QStringLiteral("client") },
                  tr("Публикую клиентскую часть…"),
                  tr("Клиент обновлён: игроки получат пак при следующем запуске."),
                  tr("Публикация клиента остановилась с кодом %1 — смотри лог ниже."), true);
        return;
    }

    runScript({ QStringLiteral("-Side"), QStringLiteral("server") },
              tr("Заливаю jar-ы пака на сервер…"),
              tr("Сервер обновлён: новый jar заработает после рестарта в панели Pterodactyl."),
              tr("Заливка на сервер остановилась с кодом %1 — смотри лог ниже."), false);
}

void BerryPublishPage::scan()
{
    m_scanComplete = false;
    m_items.clear();
    if (m_gameRoot.isEmpty() || !QFileInfo::exists(m_gameRoot))
        return;

    scanMods();
    scanResources();
    scanConfigs();
    scanEmotes();
    scanClientFiles();
    applyState();
    m_scanComplete = true;
}

void BerryPublishPage::addItem(Item item)
{
    item.size = qMax<qint64>(0, item.size);
    m_items.append(std::move(item));
}

void BerryPublishPage::scanMods()
{
    const QDir gameMods(QDir(m_gameRoot).filePath(QStringLiteral("mods")));
    QSet<QString> packJars;
    QSet<QString> packMetaJars;

    // Read from the build the author is editing: the live pack, or the snapshot
    // whose mods he is adding right now.
    const QString packRoot = buildRoot();
    // A missing pack still lets the author see the instance's own jars: that is
    // how a new pack is started, and an empty list looked like a broken page.
    const bool hasPack =
        !packRoot.isEmpty() && QFileInfo::exists(QDir(packRoot).filePath(QStringLiteral("pack.toml")));
    if (hasPack) {
        const QDir packMods(QDir(packRoot).filePath(QStringLiteral("mods")));

        const QStringList metafiles = packMods.entryList({ QStringLiteral("*.pw.toml") }, QDir::Files, QDir::Name);
        for (const QString& meta : metafiles) {
            QFile file(packMods.filePath(meta));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const QString text = QString::fromUtf8(file.readAll());
            const QString filename = field(text, QStringLiteral("filename"));
            const QString name = field(text, QStringLiteral("name"));
            const QString side = field(text, QStringLiteral("side"));
            const QString url = field(text, QStringLiteral("url"));
            if (!filename.isEmpty())
                packMetaJars.insert(filename);

            QString source = QStringLiteral("Пак");
            if (url.contains(QStringLiteral("modrinth"), Qt::CaseInsensitive))
                source = QStringLiteral("Modrinth");
            else if (url.contains(QStringLiteral("curseforge"), Qt::CaseInsensitive) ||
                     url.contains(QStringLiteral("forgecdn"), Qt::CaseInsensitive))
                source = QStringLiteral("CurseForge");
            else if (!url.isEmpty())
                source = QStringLiteral("Сайт");

            qint64 size = QFileInfo(packMods.filePath(filename)).size();
            if (size <= 0)
                size = QFileInfo(gameMods.filePath(filename)).size();

            Item item;
            item.category = Mods;
            item.name = name.isEmpty() ? QFileInfo(filename).completeBaseName() : name;
            item.relPath = QStringLiteral("mods/") + meta;
            item.side = side.isEmpty() ? QStringLiteral("both") : side;
            item.source = source;
            item.meta = side == QLatin1String("client")   ? tr("клиент")
                        : side == QLatin1String("server") ? tr("не для клиента")
                                                          : tr("обе стороны");
            if (size > 0)
                item.meta += QStringLiteral(" · ") + humanSize(size);
            item.size = size;
            item.autoDownload = side != QLatin1String("server");
            item.local = false;
            item.locked = side == QLatin1String("server");
            item.selected = true;
            addItem(item);

            if (!filename.isEmpty())
                packJars.insert(filename);
        }

        // Raw jars live in the pack and are downloaded straight from Pages; they
        // have no Modrinth/CurseForge metadata, so they are shown as pack files.
        const QStringList rawJars = packMods.entryList({ QStringLiteral("*.jar") }, QDir::Files, QDir::Name);
        for (const QString& jar : rawJars) {
            if (packJars.contains(jar))
                continue;
            Item item;
            item.category = Mods;
            item.name = QFileInfo(jar).completeBaseName();
            item.relPath = QStringLiteral("mods/") + jar;
            item.source = tr("В паке");
            item.meta = tr("локальный в паке");
            item.side = QStringLiteral("both");
            item.size = QFileInfo(packMods.filePath(jar)).size();
            item.autoDownload = false;
            item.local = false;
            item.selected = true;
            packJars.insert(jar);
            addItem(item);
        }
    }

    // Jars the developer dropped into the instance by hand. They are not part
    // of the pack yet; ticking one copies it into the pack and uploads it.
    const QStringList localJars = gameMods.entryList({ QStringLiteral("*.jar") }, QDir::Files, QDir::Name);
    for (const QString& jar : localJars) {
        if (packJars.contains(jar) || packMetaJars.contains(jar))
            continue;
        if (jar.startsWith(QStringLiteral("automodpack"), Qt::CaseInsensitive) ||
            jar.startsWith(QStringLiteral("pop_up_emotes"), Qt::CaseInsensitive))
            continue;
        Item item;
        item.category = Mods;
        item.name = QFileInfo(jar).completeBaseName();
        item.relPath = QStringLiteral("mods/") + jar;
        item.source = tr("Локальный");
        item.meta = tr("будет добавлен в пак");
        item.side = QStringLiteral("both");
        item.size = QFileInfo(gameMods.filePath(jar)).size();
        item.autoDownload = false;
        item.local = true;
        item.selected = false;
        addItem(item);
    }
}

void BerryPublishPage::scanResources()
{
    const QDir game(m_gameRoot);
    // A snapshot is edited on its own: the "already in the build" side is the
    // snapshot's build folder, not the publish folder of the live build.
    const QString sourceRoot = m_build.isEmpty() ? m_publishRoot : buildRoot();
    const bool hasPublishDir = !sourceRoot.isEmpty() && QFileInfo::exists(sourceRoot);
    const QDir published(sourceRoot);

    auto scanFolder = [&](const QString& folder, Category category) {
        auto add = [&](const QDir& base, bool personal) {
            const QDir dir(base.filePath(folder));
            const QStringList files = dir.entryList({ QStringLiteral("*.zip") }, QDir::Files, QDir::Name);
            for (const QString& name : files) {
                const QString rel = folder + QLatin1Char('/') + name;
                if (personal && hasPublishDir && QFileInfo::exists(published.filePath(rel)))
                    continue;
                Item item;
                item.category = category;
                item.name = QFileInfo(name).completeBaseName();
                item.relPath = rel;
                item.size = QFileInfo(dir.filePath(name)).size();
                bool openToAll = true;
                if (personal) {
                    item.source = tr("Твой личный");
                    item.meta = tr("останется у тебя");
                    item.local = true;
                    item.selected = false;
                    openToAll = false;
                } else {
                    item.source = tr("В сборке");
                    item.meta = humanSize(item.size) + tr(" · скачают все");
                    item.selected = true;
                }
                item.autoDownload = openToAll;
                addItem(item);
            }
        };
        add(hasPublishDir ? published : game, false);
        if (hasPublishDir)
            add(game, true);
    };

    scanFolder(QStringLiteral("resourcepacks"), ResourcePacks);
    scanFolder(QStringLiteral("shaderpacks"), Shaders);
}

void BerryPublishPage::scanConfigs()
{
    const QDir game(m_gameRoot);
    const QString sourceRoot = m_build.isEmpty() ? m_publishRoot : buildRoot();
    const QDir published(sourceRoot);
    const bool hasPublishDir = !sourceRoot.isEmpty() && published.exists();

    // Two sources, never mixed: the published folder is what players get, and
    // the author's own instance is his private copy of the same configs. Only
    // a file he ticks moves from "personal" to "published".
    auto scanSource = [&](const QString& folder, bool personal) {
        const QDir base = personal ? game : (hasPublishDir ? published : game);
        const QString root = base.filePath(folder);
        if (!QFileInfo::exists(root))
            return;
        QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString rel = folder + QLatin1Char('/') + QDir(root).relativeFilePath(path);
            if (isHiddenPath(rel) || isSecretPath(rel) || rel.endsWith(QStringLiteral(".pw.toml")) ||
                rel.endsWith(QStringLiteral(".new")))
                continue;
            if (personal) {
                // Already published: the published copy is the one that leaves.
                if (hasPublishDir && QFileInfo::exists(published.filePath(rel)))
                    continue;
            }

            Item item;
            item.category = Configs;
            item.name = QDir(root).relativeFilePath(path);
            item.relPath = rel;
            item.size = QFileInfo(path).size();
            if (personal) {
                item.source = tr("Твой личный");
                item.meta = tr("останется у тебя");
                item.local = true;
                item.selected = false;
            } else {
                item.source = tr("В сборке");
                item.meta = humanSize(item.size) + tr(" · уйдёт всем");
                item.selected = true;
            }
            addItem(item);
        }
    };

    for (const QString& folder : { QStringLiteral("config"), QStringLiteral("defaultconfigs") })
        scanSource(folder, false);
    if (hasPublishDir) {
        for (const QString& folder : { QStringLiteral("config"), QStringLiteral("defaultconfigs") })
            scanSource(folder, true);
    }
}

void BerryPublishPage::scanEmotes()
{
    const QDir game(m_gameRoot);
    const QString sourceRoot = m_build.isEmpty() ? m_publishRoot : buildRoot();
    const bool hasPublishDir = !sourceRoot.isEmpty() && QFileInfo::exists(sourceRoot);
    const QDir published(sourceRoot);

    auto scan = [&](const QDir& base, bool personal) {
        const QDir dir(base.filePath(QStringLiteral("emotes")));
        if (!dir.exists())
            return;
        const QStringList files = dir.entryList({ QStringLiteral("*.emotecraft") }, QDir::Files, QDir::Name);
        for (const QString& name : files) {
            const QString rel = QStringLiteral("emotes/") + name;
            if (personal && hasPublishDir && QFileInfo::exists(published.filePath(rel)))
                continue;
            Item item;
            item.category = Emotes;
            item.name = QFileInfo(name).completeBaseName();
            item.relPath = rel;
            const QFileInfo icon(dir.filePath(QFileInfo(name).completeBaseName() + QStringLiteral(".png")));
            item.size = QFileInfo(dir.filePath(name)).size() + (icon.isFile() ? icon.size() : 0);
            if (personal) {
                item.source = tr("Твой личный");
                item.meta = tr("останется у тебя");
                item.local = true;
                item.selected = false;
            } else {
                item.source = tr("В сборке");
                item.meta = icon.isFile() ? tr("эмоция + иконка") : tr("эмоция");
                item.selected = true;
            }
            addItem(item);
        }
    };

    scan(hasPublishDir ? published : game, false);
    if (hasPublishDir)
        scan(game, true);
}

void BerryPublishPage::scanClientFiles()
{
    const QDir game(m_gameRoot);
    for (const QString& name : { QStringLiteral("options.txt"), QStringLiteral("servers.dat") }) {
        const QFileInfo file(game.filePath(name));
        if (!file.exists())
            continue;
        Item item;
        item.category = ClientFiles;
        item.name = name;
        item.relPath = name;
        item.source = tr("Инстанс");
        item.size = file.size();
        item.meta = humanSize(item.size);
        item.selected = true;
        addItem(item);
    }
}

QString BerryPublishPage::groupKey(const Item& item) const
{
    if (item.category == Mods) {
        if (item.local)
            return tr("mods/ — твои локальные");
        if (item.locked || item.side == QLatin1String("server"))
            return tr("mods/ — только сервер");
        if (item.side == QLatin1String("client"))
            return tr("mods/ — только клиент");
        return tr("mods/ — клиент и сервер");
    }
    if (item.category == ClientFiles)
        return tr("корень игры");
    const QStringList parts = item.relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return QStringLiteral("прочее");
    if (parts.size() <= 2)
        return parts.at(0) + QLatin1Char('/');
    return parts.at(0) + QLatin1Char('/') + parts.at(1) + QLatin1Char('/');
}

void BerryPublishPage::setGroupSelected(QTreeWidgetItem* group, bool selected)
{
    if (!group)
        return;
    m_populating = true;
    for (int i = 0; i < group->childCount(); ++i) {
        QTreeWidgetItem* row = group->child(i);
        const int index = row->data(0, Qt::UserRole).toInt();
        if (index < 0 || index >= m_items.size())
            continue;
        Item& item = m_items[index];
        if (item.locked) {
            row->setCheckState(0, Qt::Checked);
            continue;
        }
        item.selected = selected;
        if (item.selected == defaultSelected(item))
            m_overrides.remove(item.relPath);
        else
            m_overrides.insert(item.relPath, item.selected);
        row->setCheckState(0, selected ? Qt::Checked : Qt::Unchecked);
    }
    group->setCheckState(0, selected ? Qt::Checked : Qt::Unchecked);
    m_populating = false;
    saveState();
    refreshSummary();
}

void BerryPublishPage::populate()
{
    if (!m_tree || !m_category)
        return;

    m_populating = true;
    for (auto it = m_categoryChecks.cbegin(); it != m_categoryChecks.cend(); ++it) {
        if (it.value())
            it.value()->setChecked(categoryEnabled(static_cast<Category>(it.key())));
    }
    m_tree->clear();
    const Category category = currentCategory();
    const bool showPersonal = m_personal && m_personal->isChecked();

    // Sorted by the folder players see the file in, so the list reads like the
    // game folder instead of one long alphabetical dump.
    QMap<QString, QTreeWidgetItem*> groups;
    for (int i = 0; i < m_items.size(); ++i) {
        const Item& item = m_items[i];
        if (category != All && item.category != category)
            continue;
        if (!matchesFilter(item))
            continue;
        if (item.local && item.category != Mods && !showPersonal)
            continue;

        const QString key = groupKey(item);
        QTreeWidgetItem* group = groups.value(key);
        if (!group) {
            group = new QTreeWidgetItem(m_tree);
            group->setText(0, key);
            group->setFirstColumnSpanned(true);
            group->setFlags(group->flags() | Qt::ItemIsUserCheckable);
            group->setCheckState(0, Qt::Unchecked);
            group->setData(0, Qt::UserRole, -1);
            // The heading text carries "N of M" counts and changes with every
            // tick; the open/closed state is keyed by the folder itself.
            group->setData(0, Qt::UserRole + 1, key);
            QFont font = group->font(0);
            font.setBold(true);
            group->setFont(0, font);
            groups.insert(key, group);
        }

        // Where the file actually ends up: the server, the game client, or both.
        QString destination = tr("Клиент");
        if (item.category == Mods) {
            if (item.locked || item.side == QLatin1String("server"))
                destination = tr("Только сервер");
            else if (item.side == QLatin1String("client"))
                destination = tr("Только клиент");
            else if (item.autoDownload)
                destination = tr("Клиент (скачает сам)");
            else
                destination = tr("Клиент + сервер");
        }

        auto* row = new QTreeWidgetItem(group);
        row->setText(0, item.name);
        row->setText(1, destination);
        row->setText(2, item.source);
        row->setText(3, item.meta);
        row->setText(4, item.relPath);
        row->setData(0, Qt::UserRole, i);
        for (int column = 0; column < 5; ++column)
            row->setToolTip(column, item.relPath);

        if (destination == QLatin1String("Только сервер"))
            row->setForeground(1, theme::Warn);
        else if (destination == QLatin1String("Только клиент") || destination == QLatin1String("Клиент (скачает сам)"))
            row->setForeground(1, theme::Ok);
        else
            row->setForeground(1, theme::Muted);

        if (item.locked) {
            row->setFlags((row->flags() | Qt::ItemIsUserCheckable) & ~Qt::ItemIsEnabled);
            row->setCheckState(0, Qt::Checked);
            row->setForeground(2, theme::Dim);
            row->setForeground(4, theme::Dim);
        } else {
            row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
            row->setCheckState(0, item.selected ? Qt::Checked : Qt::Unchecked);
            if (item.local)
                row->setForeground(2, theme::Warn);
            else if (item.source == QLatin1String("Modrinth"))
                row->setForeground(2, theme::Ok);
            else if (item.source == QLatin1String("CurseForge"))
                row->setForeground(2, theme::Warn);
            else
                row->setForeground(2, theme::Muted);
        }
    }

    // Group header: how many files it holds and how many of them leave, plus a
    // tri-state tick that selects the whole folder at once.
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        QTreeWidgetItem* group = it.value();
        int total = group->childCount();
        int chosen = 0;
        for (int i = 0; i < total; ++i)
            if (group->child(i)->checkState(0) == Qt::Checked)
                ++chosen;
        group->setText(0, QStringLiteral("%1   %2 из %3").arg(it.key()).arg(chosen).arg(total));
        group->setCheckState(0, chosen == 0 ? Qt::Unchecked : chosen == total ? Qt::Checked : Qt::PartiallyChecked);
        group->setExpanded(m_expandedFolded.value(it.key(), true));
    }

    m_populating = false;
    if (m_tree->topLevelItemCount() > 0)
        m_tree->setCurrentItem(m_tree->topLevelItem(0));
    refreshSummary();
}

bool BerryPublishPage::matchesFilter(const Item& item) const
{
    const QString query = m_search ? m_search->text().trimmed() : QString();
    if (query.isEmpty())
        return true;
    return item.name.contains(query, Qt::CaseInsensitive) || item.relPath.contains(query, Qt::CaseInsensitive) ||
           item.source.contains(query, Qt::CaseInsensitive);
}

BerryPublishPage::Category BerryPublishPage::currentCategory() const
{
    if (!m_category)
        return All;
    return static_cast<Category>(m_category->currentData().toInt());
}

void BerryPublishPage::setCategorySelected(bool selected)
{
    const Category category = currentCategory();
    for (auto& item : m_items) {
        if (item.locked || !matchesFilter(item))
            continue;
        if (category != All && item.category != category)
            continue;
        item.selected = selected;
        if (selected == defaultSelected(item))
            m_overrides.remove(item.relPath);
        else
            m_overrides.insert(item.relPath, selected);
    }
    saveState();
    populate();
    buildPreview();
}

void BerryPublishPage::refreshSummary()
{
    if (!m_count || !m_publish || !m_hint || !m_confirm)
        return;

    int selected = 0;
    int fromModrinth = 0;
    int fromCurseforge = 0;
    int selectedLocal = 0;
    int removedMods = 0;
    int toServer = 0;
    int clientOnly = 0;
    QHash<int, int> counts;

    for (const auto& item : m_items) {
        counts[static_cast<int>(item.category)]++;
        if (item.selected)
            ++selected;
        if (item.category == Mods && item.selected) {
            if (item.source == QLatin1String("Modrinth"))
                ++fromModrinth;
            else if (item.source == QLatin1String("CurseForge"))
                ++fromCurseforge;
        }
        if (item.category == Mods && item.selected && item.local)
            ++selectedLocal;
        if (item.category == Mods && !item.selected && !item.local && !item.locked)
            ++removedMods;
        if (item.selected) {
            // The server receives the pack's jars, so every selected mod is part
            // of that upload, including server-only ones. Configs, packs and
            // emotes only travel in the pack and are counted for clients alone.
            const bool isMod = item.category == Mods;
            const bool serverOnly = isMod && (item.locked || item.side == QLatin1String("server"));
            if (isMod)
                ++toServer;
            if (!serverOnly)
                ++clientOnly;
        }
    }

    // "No mods ticked" must never mean "delete every mod from the pack":
    // turning the mods switch off leaves the pack untouched instead.
    const bool keepMods = anyModSelected();
    if (!keepMods)
        removedMods = 0;

    if (m_category) {
        for (int row = 0; row < m_category->count(); ++row) {
            const int category = m_category->itemData(row).toInt();
            const QString label = m_category->itemData(row, Qt::UserRole + 1).toString();
            const int count = category == static_cast<int>(All) ? m_items.size() : counts.value(category);
            m_category->setItemText(row, QStringLiteral("%1  %2").arg(label, QString::number(count)));
        }
    }

    m_count->setText(tr("Выбрано %1 из %2 · клиентам: %3 · серверу: %4 · Modrinth: %5 · CurseForge: %6 · локальные: %7")
                         .arg(selected)
                         .arg(m_items.size())
                         .arg(clientOnly)
                         .arg(toServer)
                         .arg(fromModrinth)
                         .arg(fromCurseforge)
                         .arg(selectedLocal));

    if (!keepMods && counts.value(static_cast<int>(Mods)) > 0) {
        m_hint->setText(tr("Моды не выбраны — пак оставит их как есть, ничего не удалится. "
                           "Чтобы добавить или убрать мод, отметь его галочкой в категории «Моды»."));
        m_hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
        m_hint->show();
        m_confirm->hide();
        m_confirm->setChecked(false);
    } else if (removedMods > 0) {
        m_hint->setText(tr("Без %1 модов игроки останутся без них: файлы удалятся у всех. "
                           "Это не затронет сервер, но может сломать вход.")
                            .arg(removedMods));
        m_hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Warn.name()));
        m_hint->show();
        m_confirm->show();
    } else if (selectedLocal > 0) {
        m_hint->setText(tr("Локальные моды будут добавлены в пак и загружены на сервер."));
        m_hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
        m_hint->show();
        m_confirm->hide();
        m_confirm->setChecked(false);
    } else {
        m_hint->hide();
        m_confirm->hide();
        m_confirm->setChecked(false);
    }

    const bool blocked = removedMods > 0 && !m_confirm->isChecked();
    // A snapshot goes out as it stands, so its file ticks are not what is
    // published and an empty tick list must not disable the button.
    const bool snapshot = !m_build.isEmpty();
    m_publish->setEnabled((snapshot || selected > 0) && !blocked && !m_publishing && !m_devToolsDir.isEmpty());
    m_publish->setText(snapshot ? tr("Опубликовать всё (клиент + сервер)")
                                : tr("Опубликовать выбранное (%1)").arg(selected));
    m_publish->setToolTip(snapshot ? tr("Снапшот целиком: пак и коммит для игроков, jar-ы на сервер. "
                                       "Версия поднимется автоматически")
                                   : tr("Отправить выбранные файлы в пак и на сервер (Ctrl+Enter). "
                                        "Только клиент или только сервер — кнопками на вкладке «Публикации»."));
}

bool BerryPublishPage::anyModSelected() const
{
    return std::any_of(m_items.cbegin(), m_items.cend(), [](const Item& item) {
        return item.category == Mods && item.selected && !item.locked;
    });
}

void BerryPublishPage::showDetails(QTreeWidgetItem* row)
{
    if (!m_details)
        return;
    if (!row) {
        m_details->clear();
        return;
    }
    const int index = row->data(0, Qt::UserRole).toInt();
    if (index < 0 || index >= m_items.size()) {
        m_details->clear();
        return;
    }
    const Item& item = m_items[index];

    QString description;
    switch (item.category) {
        case Mods:
            if (item.locked)
                description = tr("Мод отмечен как серверный: клиентам он не нужен и не скачивается.");
            else if (item.local)
                description = tr("Локальный мод. Если отметить, он попадёт в пак и на сервер.");
            else if (item.autoDownload)
                description = tr("Лаунчер скачивает этот мод с %1 — в архивы он не входит.").arg(item.source);
            else
                description = tr("Файл уже лежит в паке и скачивается с GitHub Pages.");
            break;
        case ResourcePacks:
        case Shaders:
            description = tr("Файл попадёт в пак: игроки получат его при следующем запуске. "
                             "Снятая галочка удалит его из пака при публикации.");
            break;
        case Configs:
            description = tr("Файл попадёт в пак: игроки получат его при следующем запуске. "
                             "Снятая галочка удалит его из пака при публикации.");
            break;
        case Emotes:
            description = tr("Эмоция и её иконка попадут в пак и скачаются игрокам при обновлении. "
                             "Снятая галочка удалит их из пака при публикации.");
            break;
        case ClientFiles:
            description = tr("Файл попадёт в пак.");
            break;
        default:
            break;
    }

    m_details->setText(QStringLiteral("<b>%1</b><br>%2<br><span style=\"color:%3\">%4</span>")
                           .arg(item.name.toHtmlEscaped(), item.relPath.toHtmlEscaped(), theme::Dim.name(),
                                description.toHtmlEscaped()));
}

void BerryPublishPage::buildPreview()
{
    if (!m_preview || !m_previewSummary || !m_previewHint)
        return;

    m_preview->clear();
    // Compare against the build being edited, not always the live pack: while a
    // snapshot is selected, "added" and "changed" must be relative to it.
    const QString packRoot = buildRoot();
    const QDir pack(packRoot);
    const QDir game(m_gameRoot);
    const bool hasPack = !packRoot.isEmpty() && QFileInfo::exists(pack.filePath(QStringLiteral("pack.toml")));
    // Matches writeSelection(): without a single ticked mod the push leaves the
    // pack's mods untouched, so the preview must not promise removals.
    const bool keepMods = anyModSelected();

    for (auto& item : m_items) {
        item.change = Item::Change::Same;
        item.where.clear();

        if (item.category == Mods) {
            // Server-only mods never reach a client and the publish leaves them
            // alone, so they have no place in a player-facing diff.
            if (item.locked)
                continue;

            if (item.local) {
                if (!item.selected)
                    continue;
                const QString packFile = pack.filePath(item.relPath);
                if (!hasPack || !QFileInfo::exists(packFile))
                    item.change = Item::Change::Add;
                else if (sameContent(packFile, game.filePath(item.relPath)))
                    item.change = Item::Change::Same;
                else
                    item.change = Item::Change::Update;
                item.where = tr("Сервер + пак: скачают игроки");
                continue;
            }

            if (!item.selected) {
                if (!keepMods)
                    continue;
                item.change = Item::Change::Remove;
                item.where = tr("Удалится из пака у всех игроков");
                continue;
            }

            item.where = item.autoDownload ? tr("Пак: лаунчер скачает с %1").arg(item.source)
                                           : tr("Пак: файл страницы сборки");
            continue;
        }

        if (!item.selected)
            continue;

        // Emotecraft stores the icon next to the emote; both are published.
        QStringList rels{ item.relPath };
        if (item.category == Emotes && item.relPath.endsWith(QStringLiteral(".emotecraft"))) {
            const QFileInfo info(item.relPath);
            const QString icon = info.path() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".png");
            if (QFileInfo::exists(game.filePath(icon)))
                rels << icon;
        }

        bool missing = false;
        bool different = false;
        for (const QString& rel : rels) {
            const QString packFile = pack.filePath(rel);
            if (!hasPack || !QFileInfo(packFile).isFile()) {
                missing = true;
                continue;
            }
            if (!sameContent(packFile, game.filePath(rel)))
                different = true;
        }

        item.change = missing ? Item::Change::Add
                              : (different ? Item::Change::Update : Item::Change::Same);
        switch (item.category) {
            case ResourcePacks:
            case Shaders:
            case Configs:
            case Emotes:
                item.where = tr("Пак");
                break;
            case ClientFiles:
                item.where = tr("Пак");
                break;
            default:
                break;
        }
    }

    int added = 0;
    int updated = 0;
    int removed = 0;
    int same = 0;

    auto addRow = [&](const Item& item) {
        QString action;
        QColor color = theme::Dim;
        switch (item.change) {
            case Item::Change::Add:
                action = tr("Добавится");
                color = theme::Ok;
                ++added;
                break;
            case Item::Change::Update:
                action = tr("Изменится");
                color = theme::Warn;
                ++updated;
                break;
            case Item::Change::Remove:
                action = tr("Удалится");
                color = theme::Err;
                ++removed;
                break;
            case Item::Change::Same:
                action = tr("Без изменений");
                break;
        }
        auto* row = new QTreeWidgetItem(m_preview);
        row->setText(0, action);
        row->setForeground(0, color);
        row->setText(1, item.name);
        row->setText(2, item.where);
        row->setText(3, humanSize(item.size));
        for (int column = 0; column < 4; ++column)
            row->setToolTip(column, item.relPath);
        if (item.category == Mods)
            row->setForeground(1, item.local ? theme::Accent : theme::Text);
    };

    // Only real changes are listed: a hundred unchanged mods would bury the
    // handful of files that actually move. Their count stays in the summary.
    for (const auto& item : m_items) {
        if (item.where.isEmpty())
            continue;
        if (item.change == Item::Change::Same) {
            ++same;
            continue;
        }
        addRow(item);
    }

    m_previewSummary->setText(tr("<span style=\"color:%1\">Добавится %2</span> · "
                                 "<span style=\"color:%3\">Изменится %4</span> · "
                                 "<span style=\"color:%5\">Удалится %6</span> · "
                                 "<span style=\"color:%7\">Без изменений %8</span>")
                                  .arg(theme::Ok.name())
                                  .arg(added)
                                  .arg(theme::Warn.name())
                                  .arg(updated)
                                  .arg(theme::Err.name())
                                  .arg(removed)
                                  .arg(theme::Dim.name())
                                  .arg(same));

    if (!hasPack) {
        m_previewHint->setText(tr("Не найден пак сборки: сравнивать не с чем, всё показано как новое."));
        m_previewHint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Warn.name()));
    } else if (removed > 0) {
        m_previewHint->setText(tr("Снятые моды исчезнут у всех игроков при следующем обновлении. "
                                  "Серверные моды остаются на сервере и клиента не касаются."));
        m_previewHint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Warn.name()));
    } else if (added + updated == 0) {
        m_previewHint->setText(tr("Публиковать нечего: выбранные файлы уже совпадают с паком."));
        m_previewHint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    } else {
        m_previewHint->setText(tr("Пак — общий источник для игроков: они получат изменения при следующем запуске. "
                                  "Архивы launcher/ пересобираются локально; локальные jar дополнительно уходят на сервер."));
        m_previewHint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    }
}

bool BerryPublishPage::writeSelection()
{
    // Self-test: the selection file is real local state and publishing is not
    // actually run, so nothing needs to be written.
    if (m_selfTestMode)
        return true;
    QJsonArray files;
    QJsonArray keep;
    QJsonArray add;

    for (const auto& item : m_items) {
        if (!item.selected)
            continue;
        if (item.category == Mods) {
            if (item.local)
                add.append(item.relPath);
            else
                keep.append(item.relPath);
        } else {
            files.append(item.relPath);
        }
    }

    QJsonObject root;
    root.insert(QStringLiteral("files"), files);
    // A complete scan is what lets push.py treat an unticked file as removed.
    // Without the mark an empty list means "nothing to say", not "delete all".
    root.insert(QStringLiteral("files_complete"), m_scanComplete);
    root.insert(QStringLiteral("files_total"), static_cast<int>(
        std::count_if(m_items.cbegin(), m_items.cend(),
                      [](const Item& item) { return item.category != Mods; })));
    // An empty "mods" block would make push.py remove every mod from the pack
    // (anything missing from "keep" is deleted). When the author unticked the
    // whole category, leave the pack's mods alone instead.
    if (!keep.isEmpty() || !add.isEmpty()) {
        QJsonObject mods;
        mods.insert(QStringLiteral("keep"), keep);
        mods.insert(QStringLiteral("add"), add);
        root.insert(QStringLiteral("mods"), mods);
    }
    if (!m_gameRoot.isEmpty())
        root.insert(QStringLiteral("instance"), QFileInfo(m_gameRoot).dir().absolutePath());

    const QDir dir(m_devToolsDir.isEmpty() ? QDir::tempPath() : m_devToolsDir);
    m_selectionPath = dir.filePath(QStringLiteral(".publish-selection.json"));
    QSaveFile file(m_selectionPath);
    if (!file.open(QIODevice::WriteOnly)) {
        m_selectionPath.clear();
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        m_selectionPath.clear();
        return false;
    }
    return true;
}

void BerryPublishPage::appendLog(const QString& text)
{
    if (!m_log)
        return;
    QTextCursor cursor(m_log->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
}

void BerryPublishPage::setStatus(const QString& text, const QColor& color)
{
    if (!m_status)
        return;
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
    m_status->setText(text);
}

void BerryPublishPage::openBackups()
{
    const QString root = backupsDir();
    if (root.isEmpty()) {
        setStatus(tr("Бекапы доступны только там, где установлен модуль разработчика."), theme::Warn);
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Бекапы инстанса"));
    dialog.setMinimumSize(640, 360);
    dialog.resize(780, 440);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = new QLabel(tr("Бекап создаётся автоматически перед каждой публикацией, а кнопкой ниже "
                               "снимок можно сделать и вручную. Восстановление не удаляет текущие файлы, "
                               "но перезаписывает совпадающие."),
                            &dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* list = new QTreeWidget(&dialog);
    list->setColumnCount(4);
    list->setHeaderLabels({ tr("Когда"), tr("Статус"), tr("Файлов"), tr("Объём") });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAlternatingRowColors(true);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    list->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    layout->addWidget(list, 1);

    auto* empty = new QLabel(tr("Бекапов ещё нет: сделай снимок кнопкой «Снимок сейчас»."), &dialog);
    empty->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(empty);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(8);
    auto* snapshot = new QPushButton(tr("Снимок сейчас"), &dialog);
    auto* openFolder = new QPushButton(tr("Открыть папку"), &dialog);
    auto* remove = new QPushButton(tr("Удалить"), &dialog);
    auto* restore = new QPushButton(tr("Восстановить"), &dialog);
    restore->setObjectName(QStringLiteral("primary"));
    auto* close = new QPushButton(tr("Закрыть"), &dialog);
    buttons->addWidget(snapshot);
    buttons->addWidget(openFolder);
    buttons->addStretch(1);
    buttons->addWidget(remove);
    buttons->addWidget(close);
    buttons->addWidget(restore);
    layout->addLayout(buttons);

    const QDir dir(root);
    auto fill = [&] {
        list->clear();
        const QVector<BackupEntry> entries = readBackups(dir);
        for (int index = 0; index < entries.size(); ++index) {
            const BackupEntry& entry = entries.at(index);
            const bool published = entry.meta.value(QStringLiteral("published")).toBool();
            const QString restoredAt = entry.meta.value(QStringLiteral("restoredAt")).toString();
            const bool newest = index == 0;

            // What this snapshot means right now, newest first: the live state,
            // the one players already run, or a plain local rollback point.
            QString status;
            QColor tone = theme::Muted;
            if (published && newest) {
                status = tr("Опубликован · текущий");
                tone = theme::Ok;
            } else if (published) {
                status = tr("Опубликован");
                tone = theme::Ok;
            } else if (newest) {
                status = tr("Текущее состояние");
                tone = theme::Text;
            } else if (!restoredAt.isEmpty()) {
                status = tr("Восстановлен");
                tone = theme::Warn;
            } else {
                status = tr("Просто снимок");
            }

            auto* row = new QTreeWidgetItem(list);
            row->setText(0, entry.meta.value(QStringLiteral("time")).toString(entry.name));
            row->setText(1, status);
            row->setText(2, QString::number(entry.meta.value(QStringLiteral("files")).toInt()));
            row->setText(3, humanSize(static_cast<qint64>(entry.meta.value(QStringLiteral("bytes")).toDouble())));
            row->setForeground(1, tone);
            if (newest) {
                QFont font = row->font(0);
                font.setBold(true);
                row->setFont(0, font);
            }

            QStringList tip{ QDir::toNativeSeparators(dir.filePath(entry.name)) };
            if (published) {
                QString when = entry.meta.value(QStringLiteral("publishedAt")).toString();
                const QString version = entry.meta.value(QStringLiteral("packVersion")).toString();
                const QString commit = entry.meta.value(QStringLiteral("packCommit")).toString();
                QString line = tr("Опубликован %1").arg(when);
                if (!version.isEmpty())
                    line += tr(" · пак %1").arg(version);
                if (!commit.isEmpty())
                    line += QStringLiteral(" · ") + commit;
                tip << line;
            } else {
                tip << tr("Игрокам не отправлялся: только точка отката.");
            }
            if (!restoredAt.isEmpty())
                tip << tr("Из него восстанавливались %1").arg(restoredAt);
            row->setToolTip(1, tip.join(QLatin1Char('\n')));
            row->setData(0, Qt::UserRole, entry.name);
            row->setToolTip(0, tip.first());
        }
        const bool has = list->topLevelItemCount() > 0;
        empty->setVisible(!has);
        restore->setEnabled(has);
        remove->setEnabled(has);
        if (has)
            list->setCurrentItem(list->topLevelItem(0));
    };

    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(snapshot, &QPushButton::clicked, &dialog, [this, &dialog] {
        dialog.accept();
        snapshotNow();
    });
    connect(openFolder, &QPushButton::clicked, &dialog, [this, root] { openPath(root); });
    connect(remove, &QPushButton::clicked, &dialog, [this, dir, list, &dialog, fill] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        const QString name = row->data(0, Qt::UserRole).toString();
        const auto answer = QMessageBox::question(&dialog, tr("Удалить бекап"),
                                                  tr("Снимок «%1» будет удалён. Файлы инстанса это не затронет.")
                                                      .arg(row->text(0)),
                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        if (!QDir(dir.filePath(name)).removeRecursively()) {
            QMessageBox::warning(&dialog, tr("Удалить бекап"),
                                 tr("Не удалось удалить «%1». Закрой файлы этого снимка и попробуй снова.")
                                     .arg(row->text(0)));
            return;
        }
        fill();
        updateBackupsButton();
    });
    connect(restore, &QPushButton::clicked, &dialog, [this, list, &dialog] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        const QString name = row->data(0, Qt::UserRole).toString();
        const auto answer = QMessageBox::question(&dialog, tr("Восстановить бекап"),
                                                  tr("Файлы инстанса вернутся к состоянию «%1».\n"
                                                     "Текущая сборка не удаляется, но совпадающие файлы "
                                                     "будут перезаписаны. Продолжить?")
                                                      .arg(row->text(0)),
                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        dialog.accept();
        restoreBackup(name);
    });

    fill();
    if (!m_shotFile.isEmpty()) {
        // Review run: draw the dialog once and keep it as evidence instead of
        // waiting for a click that never comes in a headless capture.
        dialog.show();
        QApplication::processEvents();
        dialog.grab().save(m_shotFile);
        return;
    }
    dialog.exec();
}

void BerryPublishPage::updateBackupsButton()
{
    if (!m_backups)
        return;
    const QString root = backupsDir();
    const int count = root.isEmpty() ? 0 : readBackups(QDir(root)).size();
    m_backups->setText(count > 0 ? tr("Бекапы (%1)").arg(count) : tr("Бекапы"));
}

QString BerryPublishPage::snapshotsDir() const
{
    if (m_devToolsDir.isEmpty())
        return QString();
    return QDir(m_devToolsDir).filePath(QStringLiteral("snapshots"));
}

void BerryPublishPage::updateSnapshotsButton()
{
    if (!m_snapshots)
        return;
    const QString root = snapshotsDir();
    int count = 0;
    if (!root.isEmpty())
        count = readBackups(QDir(root)).size();
    m_snapshots->setText(count > 0 ? tr("Снапшоты (%1)").arg(count) : tr("Снапшоты"));
}

void BerryPublishPage::openSnapshots()
{
    const QString root = snapshotsDir();
    if (root.isEmpty()) {
        setStatus(tr("Снапшоты доступны только там, где установлен модуль разработчика."), theme::Warn);
        return;
    }
    QDir().mkpath(root);

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Снапшоты сборки"));
    dialog.setMinimumSize(760, 380);
    dialog.resize(940, 480);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = new QLabel(tr("Снапшот — это сама сборка, которая уходит игрокам: моды, конфиги, ресурспаки, "
                               "шейдеры, эмоции и оба архива установки, плюс jar-ы для сервера. «Работать с этим» "
                               "перезапускает редактор на этом снапшоте: моды, ресурспаки и шейдеры из каталога "
                               "ставятся прямо в него. «Опубликовать клиент» "
                               "обновляет пак и архивы у всех игроков, «Опубликовать сервер» заливает jar-ы по SFTP "
                               "из .env."),
                            &dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* list = new QTreeWidget(&dialog);
    list->setColumnCount(6);
    list->setHeaderLabels({ tr("Когда"), tr("Пак"), tr("Коммит"), tr("Клиент"), tr("Сервер"), tr("Объём") });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAlternatingRowColors(true);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column = 1; column < 6; ++column)
        list->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    layout->addWidget(list, 1);

    auto* empty = new QLabel(tr("Снапшотов ещё нет: сделай снимок кнопкой «Снимок сейчас»."), &dialog);
    empty->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(empty);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(8);
    auto* create = new QPushButton(tr("Снимок сейчас"), &dialog);
    auto* openFolder = new QPushButton(tr("Открыть папку"), &dialog);
    auto* copy = new QPushButton(tr("Копировать"), &dialog);
    auto* remove = new QPushButton(tr("Удалить"), &dialog);
    auto* close = new QPushButton(tr("Закрыть"), &dialog);
    auto* pushClient = new QPushButton(tr("Опубликовать клиент"), &dialog);
    auto* pushServer = new QPushButton(tr("Опубликовать сервер"), &dialog);
    auto* work = new QPushButton(tr("Работать с этим"), &dialog);
    auto* setActive = new QPushButton(tr("Сделать активной"), &dialog);
    work->setToolTip(tr("Открыть этот снапшот в редакторе: моды и паки ставятся прямо в него"));
    setActive->setToolTip(tr("Отметить снапшот как сборку, которая сейчас у игроков"));
    pushClient->setObjectName(QStringLiteral("primary"));
    buttons->addWidget(create);
    buttons->addWidget(work);
    buttons->addWidget(copy);
    buttons->addWidget(openFolder);
    buttons->addStretch(1);
    buttons->addWidget(remove);
    buttons->addWidget(setActive);
    buttons->addWidget(pushClient);
    buttons->addWidget(pushServer);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    const QDir dir(root);
    auto fill = [&] {
        list->clear();
        const QVector<BackupEntry> entries = readBackups(dir);
        const QString active = activeSnapshot();
        for (const BackupEntry& entry : entries) {
            const QJsonObject pushed = entry.meta.value(QStringLiteral("pushed")).toObject();
            const QJsonObject client = pushed.value(QStringLiteral("client")).toObject();
            const QJsonObject server = pushed.value(QStringLiteral("server")).toObject();
            const bool dirty = entry.meta.value(QStringLiteral("dirty")).toBool();
            const bool isActive = entry.name == active;

            auto* row = new QTreeWidgetItem(list);
            QString when = entry.meta.value(QStringLiteral("time")).toString(entry.name);
            if (isActive)
                when += tr(" · у игроков");
            row->setText(0, when);
            if (isActive)
                row->setForeground(0, theme::Ok);
            row->setText(1, entry.meta.value(QStringLiteral("version")).toString());
            row->setText(2, entry.meta.value(QStringLiteral("commit")).toString());
            row->setText(3, client.isEmpty() ? tr("не отправлен")
                                             : tr("опубликован %1").arg(client.value(QStringLiteral("time")).toString()));
            row->setText(4, server.isEmpty()
                               ? tr("не отправлен")
                               : tr("%1 jar · %2").arg(server.value(QStringLiteral("uploaded")).toInt())
                                     .arg(server.value(QStringLiteral("time")).toString()));
            row->setText(5, humanSize(static_cast<qint64>(entry.meta.value(QStringLiteral("bytes")).toDouble())));
            row->setForeground(3, client.isEmpty() ? theme::Muted : theme::Ok);
            row->setForeground(4, server.isEmpty() ? theme::Muted : theme::Ok);

            QStringList tip{ QDir::toNativeSeparators(dir.filePath(entry.name)) };
            const QString note = entry.meta.value(QStringLiteral("note")).toString();
            if (!note.isEmpty())
                tip << note;
            tip << tr("Файлов: %1 · jar: %2")
                       .arg(entry.meta.value(QStringLiteral("files")).toInt())
                       .arg(entry.meta.value(QStringLiteral("mods")).toInt());
            if (dirty)
                tip << tr("В паке были неотправленные правки: клиент получит их после публикации.");
            const QString copiedFrom = entry.meta.value(QStringLiteral("copiedFrom")).toString();
            if (!copiedFrom.isEmpty())
                tip << tr("Копия снапшота %1").arg(copiedFrom);
            row->setToolTip(0, tip.join(QLatin1Char('\n')));
            row->setData(0, Qt::UserRole, entry.name);
        }
        const bool has = list->topLevelItemCount() > 0;
        empty->setVisible(!has);
        for (QPushButton* button : { copy, remove, pushClient, pushServer, work, setActive })
            button->setEnabled(has);
        if (has)
            list->setCurrentItem(list->topLevelItem(0));
    };

    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(create, &QPushButton::clicked, &dialog, [this, &dialog] {
        dialog.accept();
        snapshotBuildNow();
    });
    connect(openFolder, &QPushButton::clicked, &dialog, [this, root] { openPath(root); });
    connect(copy, &QPushButton::clicked, &dialog, [this, list, &dialog] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        const QString name = row->data(0, Qt::UserRole).toString();
        dialog.accept();
        copySnapshot(name);
    });
    connect(remove, &QPushButton::clicked, &dialog, [this, dir, list, &dialog, fill] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        const QString name = row->data(0, Qt::UserRole).toString();
        const auto answer = QMessageBox::question(&dialog, tr("Удалить снапшот"),
                                                  tr("Снапшот «%1» будет удалён. Пак, инстанс и то, что уже "
                                                     "получили игроки, это не затронет.")
                                                      .arg(row->text(0)),
                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        // The removal, the players' mark and the restart of a window that was
        // editing this build are one operation: the dialog only asks.
        deleteSnapshot(name, true);
        fill();
    });
    connect(pushClient, &QPushButton::clicked, &dialog, [this, list, &dialog] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        dialog.accept();
        pushSnapshot(row->data(0, Qt::UserRole).toString(), QStringLiteral("client"));
    });
    connect(pushServer, &QPushButton::clicked, &dialog, [this, list, &dialog] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        dialog.accept();
        pushSnapshot(row->data(0, Qt::UserRole).toString(), QStringLiteral("server"));
    });
    connect(setActive, &QPushButton::clicked, &dialog, [this, list, &dialog] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        const QString name = row->data(0, Qt::UserRole).toString();
        dialog.accept();
        setActiveSnapshot(name);
    });
    // «Работать с этим» restarts the window on another snapshot. The request
    // is carried out after the dialog has returned: reopening the window while
    // this one still ran inside the dialog's own event loop closed the editor
    // under that loop, and the window went away with it.
    QString workName;
    connect(work, &QPushButton::clicked, &dialog, [this, list, &dialog, &workName] {
        QTreeWidgetItem* row = list->currentItem();
        if (!row)
            return;
        const QString name = row->data(0, Qt::UserRole).toString();
        dialog.accept();
        // The mods, resource packs and shaders pages write into the instance,
        // and that instance's `minecraft` is a junction to one snapshot's build.
        // Selecting a snapshot must therefore move the whole window, not only
        // this page: the editor reopens on the chosen build and every install
        // from Prism's catalog lands there.
        if (!m_selfTestMode) {
            workName = name;
            return;
        }
        // The picker has to show the same build the page now edits.
        if (m_buildPick) {
            const int index = m_buildPick->findData(name);
            if (index >= 0) {
                m_buildsLoading = true;
                m_buildPick->setCurrentIndex(index);
                m_buildsLoading = false;
            }
        }
        selectBuild(name);
    });

    fill();
    dialog.exec();

    // The dialog has returned and the page is still intact: the restart is a
    // plain request now instead of one made under the dialog's modal loop.
    if (!workName.isEmpty())
        workOnSnapshot(workName);
}

void BerryPublishPage::snapshotBuildNow()
{
    if (m_publishing || m_devToolsDir.isEmpty())
        return;
    runScript({ QStringLiteral("-SnapshotNow") }, tr("Снимаю текущую сборку…"),
              tr("Снапшот готов — он в «Снапшотах», оттуда его можно отправить снова."),
              tr("Снимок остановился с кодом %1 — смотри лог ниже."), false);
}

void BerryPublishPage::pushSnapshot(const QString& name, const QString& side)
{
    if (m_publishing || m_devToolsDir.isEmpty())
        return;
    // The module's self-test proves the menu item reached its handler; the
    // confirmation box and the script are not part of that run, and a modal
    // box here would hang it.
    if (m_selfTestMode)
        return;
    if (m_instance && m_instance->isRunning()) {
        setStatus(tr("Закрой Minecraft: публикация снапшота меняет файлы сборки."), theme::Warn);
        return;
    }
    const bool both = side == QLatin1String("both");
    const bool client = side == QLatin1String("client") || both;
    QString question;
    if (both)
        question = tr("Снапшот «%1» станет текущей сборкой (пак, архивы, коммит), а его jar-ы будут "
                       "залиты на сервер. Игроки получат его при следующем запуске. Продолжить?");
    else if (client)
        question = tr("Снапшот «%1» станет текущей сборкой: пак, архивы установки и коммит. "
                       "Все игроки получат его при следующем запуске. Продолжить?");
    else
        question = tr("Jar-ы снапшота «%1» будут залиты на сервер по SFTP. Пак и игроки не изменятся. "
                       "Продолжить?");
    const QString title = both ? tr("Опубликовать сборку")
                               : client ? tr("Опубликовать клиент") : tr("Опубликовать сервер");
    const auto answer = QMessageBox::question(this, title, question.arg(name), QMessageBox::Yes | QMessageBox::No,
                                              QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    QString start = client ? tr("Отправляю снапшот %1 игрокам…").arg(name)
                           : tr("Заливаю jar-ы снапшота %1 на сервер…").arg(name);
    if (both)
        start = tr("Публикую снапшот %1: игроки и сервер…").arg(name);
    QString success = client ? tr("Готово: игроки получат сборку при следующем запуске.")
                             : tr("Готово: сервер получил jar-ы снапшота.");
    if (both)
        success = tr("Готово: игроки получат снапшот при следующем запуске, jar-ы на сервере.");
    runScript({ QStringLiteral("-PushSnapshot"), name, QStringLiteral("-Side"), side }, start, success,
              tr("Отправка остановилась с кодом %1 — смотри лог ниже."), true);
}

void BerryPublishPage::copySnapshot(const QString& name)
{
    if (m_publishing || m_devToolsDir.isEmpty())
        return;
    runScript({ QStringLiteral("-CopySnapshot"), name }, tr("Копирую снапшот %1…").arg(name),
              tr("Копия готова — она в «Снапшотах» с текущим временем."),
              tr("Копирование остановилось с кодом %1 — смотри лог ниже."), false);
}

void BerryPublishPage::setActiveSnapshot(const QString& name)
{
    if (m_publishing || m_devToolsDir.isEmpty() || name.isEmpty())
        return;
    runScript({ QStringLiteral("-SetActive"), name }, tr("Отмечаю сборку %1 как ту, что у игроков…").arg(name),
              tr("Готово: этот снапшот считается опубликованной сборкой."),
              tr("Не удалось отметить сборку: код %1 — смотри лог ниже."), false);
}

bool BerryPublishPage::writeActiveSnapshot(const QString& name) const
{
    const QString root = snapshotsDir();
    if (root.isEmpty())
        return false;
    // An empty name clears the mark: no snapshot is left to point at.
    QJsonObject payload;
    payload.insert(QStringLiteral("name"), name);
    payload.insert(QStringLiteral("time"),
                   QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    QSaveFile file(QDir(root).filePath(QStringLiteral("active.json")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    file.write(QJsonDocument(payload).toJson(QJsonDocument::Indented));
    return file.commit();
}

void BerryPublishPage::workOnSnapshot(const QString& name)
{
    if (name.isEmpty())
        return;
    // The restarted window takes the build it edits from the module state; the
    // chosen snapshot has to survive the restart or the page would reopen on
    // the previous build while the window is bound to this one.
    m_build = name;
    saveState();
    // The mods and shaders pages write into `<instance>/minecraft`, a junction
    // to one snapshot's build: the window itself has to move, not only this
    // page. Main starts the next window after Prism's event loop has returned,
    // so the new process never races this one for the editor's data folder.
    berry::requestEditorSnapshot(name);

    // Close the window the way its «Закрыть» button does, queued, rather than
    // quitting the application from inside this click (or the dialog's own
    // event loop): a quit there took the window and the page away while the
    // dialog was still on the stack and the editor crashed instead of
    // reopening. The queued close returns to the event loop first, then
    // Prism's normal window-close path saves the build and main starts the
    // next editor on the requested snapshot.
    if (auto* top = window()) {
        QMetaObject::invokeMethod(top, &QWidget::close, Qt::QueuedConnection);
        return;
    }
    QCoreApplication::quit();
}

bool BerryPublishPage::deleteSnapshot(const QString& name, bool interactive)
{
    const QString root = snapshotsDir();
    if (root.isEmpty() || name.isEmpty() || !QFileInfo::exists(QDir(root).filePath(name)))
        return false;

    const bool wasActive = name == activeSnapshot();
    if (!QDir(QDir(root).filePath(name)).removeRecursively()) {
        if (interactive)
            QMessageBox::warning(this, tr("Удалить снапшот"),
                                 tr("Не удалось удалить «%1»: файлы снапшота заняты.").arg(name));
        return false;
    }
    updateSnapshotsButton();
    refreshBuilds();

    // active.json must not keep naming a folder that is gone: the module then
    // reports no active build. The newest remaining snapshot takes over, the
    // same one the list shows first.
    const QVector<BackupEntry> remaining = readBackups(QDir(root));
    if (wasActive) {
        // An empty name clears the mark: a deleted build must never stay "the
        // one players are on", even when it was the last snapshot.
        const QString next = remaining.isEmpty() ? QString() : remaining.first().name;
        if (!writeActiveSnapshot(next))
            berry::logEditorStart(QStringLiteral("delete %1: active.json not written").arg(name));
    }

    const QString shown = QString::fromUtf8(qgetenv("BERRY_DEVTOOLS_SNAPSHOT_NAME"));
    if (shown.isEmpty() || name != shown)
        return true;

    // The window was editing the snapshot just deleted: its `minecraft`
    // junction points at a folder that no longer exists, so every install from
    // the mods page would fail until it was reopened by hand. Move it to the
    // build that is now newest, or close it when nothing is left.
    if (remaining.isEmpty()) {
        if (interactive)
            QMessageBox::information(this, tr("Снапшоты"),
                                     tr("Снапшот «%1» был последним: редактор закроется. Сделай новый снимок "
                                        "и открой редактор снова.")
                                         .arg(name));
        writeActiveSnapshot(QString());
        berry::logEditorStart(QStringLiteral("delete %1: last snapshot, closing the editor").arg(name));
        QCoreApplication::quit();
        return true;
    }
    berry::logEditorStart(QStringLiteral("delete %1: reopening the editor on %2").arg(name, remaining.first().name));
    workOnSnapshot(remaining.first().name);
    return true;
}

QString BerryPublishPage::activeSnapshot() const
{
    const QString root = snapshotsDir();
    if (root.isEmpty())
        return QString();
    const QJsonObject payload = readJsonObject(QDir(root).filePath(QStringLiteral("active.json")));
    const QString name = payload.value(QStringLiteral("name")).toString();
    if (name.isEmpty() || !QFileInfo::exists(QDir(root).filePath(name + QStringLiteral("/manifest.json"))))
        return QString();
    return name;
}

QString BerryPublishPage::buildRoot() const
{
    if (m_build.isEmpty() || m_devToolsDir.isEmpty())
        return m_packRoot;
    const QString root = QDir(snapshotsDir()).filePath(m_build + QStringLiteral("/build"));
    if (!QFileInfo::exists(QDir(root).filePath(QStringLiteral("pack.toml"))))
        return m_packRoot;
    return root;
}

void BerryPublishPage::refreshBuilds()
{
    if (!m_buildPick)
        return;
    m_buildsLoading = true;
    m_buildPick->clear();
    m_buildPick->addItem(tr("Текущий пак (живая сборка)"), QString());
    const QString active = activeSnapshot();
    const QDir dir(snapshotsDir());
    const QStringList names = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
    for (const QString& name : names) {
        const QJsonObject meta = readJsonObject(dir.filePath(name + QStringLiteral("/manifest.json")));
        if (meta.value(QStringLiteral("kind")).toString() != QLatin1String("build"))
            continue;
        QString label = meta.value(QStringLiteral("time")).toString(name);
        const QString version = meta.value(QStringLiteral("version")).toString();
        if (!version.isEmpty())
            label += tr(" · пак %1").arg(version);
        if (name == active)
            label += tr(" · у игроков");
        m_buildPick->addItem(label, name);
    }
    int index = m_buildPick->findData(m_build);
    if (index < 0) {
        // The selected snapshot was deleted outside the editor: fall back to the
        // live pack instead of editing a folder that no longer exists.
        m_build.clear();
        index = 0;
    }
    m_buildPick->setCurrentIndex(index);
    m_buildsLoading = false;
    updateBuildBar();
}

void BerryPublishPage::selectBuild(const QString& name)
{
    if (m_publishing) {
        // The picker is disabled while a script runs, but a queued signal must
        // not switch the build under it either.
        if (m_buildPick) {
            m_buildsLoading = true;
            m_buildPick->setCurrentIndex(qMax(0, m_buildPick->findData(m_build)));
            m_buildsLoading = false;
        }
        return;
    }
    m_build = name;
    saveState();
    scan();
    populate();
    buildPreview();
    loadClients();
    updateBuildBar();
}

void BerryPublishPage::updateBuildBar()
{
    const QString root = buildRoot();
    const bool snapshot = !m_build.isEmpty();
    if (m_context) {
        m_context->setText(root.isEmpty() ? tr("Сборка не найдена — проверь PACKWIZ_DIR в .env модуля разработчика")
                                          : snapshot ? tr("Снапшот: %1").arg(QDir::toNativeSeparators(root))
                                                     : tr("Пак: %1").arg(QDir::toNativeSeparators(root)));
    }
    if (m_buildNote) {
        m_buildNote->setText(snapshot
                                 ? tr("Правишь готовую сборку: всё, что добавишь или уберёшь здесь, при "
                                      "публикации уйдёт игрокам и на сервер. «Опубликовать» отправляет этот "
                                      "снапшот целиком и сам поднимает версию.")
                                 : tr("Правишь живой пак: список сравнивает инстанс с паком, а «Опубликовать» "
                                      "собирает сборку из инстанса; снятая галочка удалит файл у игроков. "
                                      "Выбери снапшот, чтобы работать с уже выпущенной сборкой."));
    }
    if (m_addToBuild)
        m_addToBuild->setEnabled(!m_publishing && !root.isEmpty());
}

void BerryPublishPage::appendInstallLog(const QByteArray& output)
{
    appendLog(QString::fromLocal8Bit(output));
}

bool BerryPublishPage::addFileToBuild(const QString& path, const QString& folder, QString* error)
{
    const QString root = buildRoot();
    const QFileInfo source(path);
    const auto refuse = [this, error](const QString& message) {
        if (error)
            *error = message;
        setStatus(message, theme::Err);
        return false;
    };
    if (root.isEmpty() || !source.isFile())
        return refuse(tr("Файл не найден: %1").arg(QDir::toNativeSeparators(path)));
    const QDir dir(QDir(root).filePath(folderForKind(folder)));
    if (!QDir().mkpath(dir.absolutePath()))
        return refuse(tr("Не удалось создать папку %1").arg(QDir::toNativeSeparators(dir.absolutePath())));
    const QString target = dir.filePath(source.fileName());
    if (QFileInfo(target).absoluteFilePath() == source.absoluteFilePath())
        return refuse(tr("Этот файл уже в сборке."));
    if (QFileInfo::exists(target)) {
        const auto answer = QMessageBox::question(
            this, tr("Заменить файл в сборке"),
            tr("В сборке уже есть «%1». Заменить его этим файлом?").arg(source.fileName()), QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            if (error)
                *error = tr("замена отменена");
            return false;
        }
        // Remove the name first: a replacement is a new file, and nothing the
        // old name held on disk is written through.
        if (!QFile::remove(target))
            return refuse(tr("Не удалось заменить %1: файл занят.").arg(QDir::toNativeSeparators(target)));
    }
    if (!QFile::copy(path, target))
        return refuse(tr("Не удалось скопировать %1 в сборку.").arg(source.fileName()));
    scan();
    populate();
    buildPreview();
    loadClients();
    setStatus(tr("В сборке: %1 (%2)")
                  .arg(source.fileName(), m_build.isEmpty() ? tr("живой пак") : tr("снапшот %1").arg(m_build)),
              theme::Ok);
    return true;
}

void BerryPublishPage::downloadIntoBuild(const QString& url, const QString& folder,
                                         std::function<void(bool, const QString&)> done)
{
    const auto finish = [done](bool ok, const QString& message) {
        if (done)
            done(ok, message);
    };
    const QString root = buildRoot();
    if (root.isEmpty() || url.isEmpty() || m_publishing) {
        finish(false, tr("скачивать некуда: сборка не найдена или идёт публикация"));
        return;
    }
    const QUrl target(url);
    if (!target.isValid() || target.scheme() != QLatin1String("https")) {
        setStatus(tr("Нужна прямая ссылка https:// на файл."), theme::Err);
        finish(false, tr("нужна прямая ссылка https:// на файл"));
        return;
    }
    QString name = QFileInfo(target.path()).fileName();
    if (name.isEmpty())
        name = QStringLiteral("download");
    if (!name.contains(QLatin1Char('.')))
        name += folder == QLatin1String("mods") ? QStringLiteral(".jar") : QStringLiteral(".zip");

    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QNetworkRequest request(target);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = m_net->get(request);

    m_log->clear();
    m_log->show();
    appendLog(tr("Скачивание: %1\n"
                 "Куда: %2\n")
                  .arg(url, QDir::toNativeSeparators(QDir(root).filePath(folder))));
    setStatus(tr("Скачиваю %1…").arg(name), theme::Muted);

    connect(reply, &QNetworkReply::finished, this, [this, reply, root, folder, name, finish] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            appendLog(reply->errorString() + QLatin1Char('\n'));
            setStatus(tr("Не удалось скачать: %1").arg(reply->errorString()), theme::Err);
            finish(false, reply->errorString());
            return;
        }
        const QByteArray payload = reply->readAll();
        if (payload.isEmpty()) {
            setStatus(tr("Сервер отдал пустой файл — проверь ссылку."), theme::Err);
            finish(false, tr("сервер отдал пустой файл"));
            return;
        }
        const QDir dir(QDir(root).filePath(folderForKind(folder)));
        QDir().mkpath(dir.absolutePath());
        const QString path = dir.filePath(name);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size() || !file.commit()) {
            setStatus(tr("Не удалось сохранить %1").arg(QDir::toNativeSeparators(path)), theme::Err);
            finish(false, tr("не удалось сохранить %1").arg(QDir::toNativeSeparators(path)));
            return;
        }
        appendLog(tr("Готово: %1\n").arg(QDir::toNativeSeparators(path)));
        scan();
        populate();
        buildPreview();
        loadClients();
        setStatus(tr("В сборке: %1").arg(name), theme::Ok);
        finish(true, path);
    });
}

void BerryPublishPage::installFromModrinth(const QString& slug, std::function<void(bool, const QString&)> done)
{
    const auto finish = [done](bool ok, const QString& message) {
        if (done)
            done(ok, message);
    };
    const QString root = buildRoot();
    if (root.isEmpty() || m_publishing) {
        finish(false, tr("ставить некуда: сборка не найдена или идёт публикация"));
        return;
    }
    if (m_install) {
        setStatus(tr("Установка уже идёт — дождись окончания."), theme::Warn);
        finish(false, tr("установка уже идёт"));
        return;
    }
    const QString packwiz = findPackwizBinary(m_devToolsDir);
    if (packwiz.isEmpty()) {
        setStatus(tr("packwiz не найден: укажи PACKWIZ_EXE в .env модуля разработчика или добавь его в PATH."),
                  theme::Err);
        finish(false, tr("packwiz не найден"));
        return;
    }
    if (!QFileInfo::exists(QDir(root).filePath(QStringLiteral("pack.toml")))) {
        setStatus(tr("Папка сборки не похожа на пак — ставить мод некуда."), theme::Err);
        finish(false, tr("папка сборки не похожа на пак"));
        return;
    }
    // A snapshot holds the build's files but packwiz needs an index to work on
    // it, and `refresh` cannot create one from nothing. Older snapshots have no
    // index.toml at all, so it is seeded once from the live pack; packwiz then
    // owns it like in any other pack folder.
    const QString buildIndex = QDir(root).filePath(QStringLiteral("index.toml"));
    const bool needRefresh = !QFileInfo::exists(buildIndex);
    if (needRefresh) {
        const QString packIndex = QDir(m_packRoot).filePath(QStringLiteral("index.toml"));
        if (!QFileInfo::exists(packIndex) || !QFile::copy(packIndex, buildIndex)) {
            setStatus(tr("В снапшоте нет index.toml, и взять его из пака не удалось: установка с Modrinth "
                         "невозможна."),
                      theme::Err);
            finish(false, tr("нет index.toml и не удалось скопировать его из пака"));
            return;
        }
        appendInstallLog(tr("index.toml скопирован из пака\n").toUtf8());
    }

    // Which project is it, and is it already in this build? The project id is
    // what the mod's metafile stores, so the check needs no filename guessing
    // and a second install cannot leave two metafiles for one mod.
    QString projectId = slug;
    {
        // curl, not QNetworkAccessManager: on this stack the API host stalls the
        // Qt HTTP layer for minutes while the CDN downloads fine, and an
        // install button must not freeze the window. -m bounds the wait.
        QProcess api;
        api.start(QStringLiteral("curl"), { QStringLiteral("-sS"), QStringLiteral("-m"), QStringLiteral("20"),
                                            QStringLiteral("-H"), QStringLiteral("User-Agent: BerryTrip-devtools"),
                                            QStringLiteral("https://api.modrinth.com/v2/project/") + slug });
        if (api.waitForFinished(22000) && api.exitCode() == 0) {
            const QJsonObject project = QJsonDocument::fromJson(api.readAllStandardOutput()).object();
            if (!project.value(QStringLiteral("id")).toString().isEmpty())
                projectId = project.value(QStringLiteral("id")).toString();
        } else {
            appendInstallLog(tr("Modrinth API: %1\n")
                                 .arg(QString::fromLocal8Bit(api.readAllStandardError()))
                                 .toUtf8());
        }
    }
    const QDir metaDir(QDir(root).filePath(QStringLiteral("mods")));
    const QString marker = QStringLiteral("mod-id = \"%1\"").arg(projectId);
    for (const QString& meta : metaDir.entryList({ QStringLiteral("*.pw.toml") }, QDir::Files, QDir::Name)) {
        QFile file(metaDir.filePath(meta));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        if (!QString::fromUtf8(file.readAll()).contains(marker))
            continue;
        setStatus(tr("Этот мод уже в сборке: %1").arg(meta), theme::Warn);
        finish(false, tr("мод уже в сборке: %1").arg(meta));
        return;
    }

    m_log->clear();
    m_log->show();
    appendInstallLog(tr("Modrinth: %1\nКуда: %2\n")
                         .arg(slug, QDir::toNativeSeparators(root))
                         .toUtf8());
    setStatus(tr("Ставлю «%1» с Modrinth…").arg(slug), theme::Muted);

    auto* process = new QProcess(this);
    m_install = process;
    process->setWorkingDirectory(root);
    process->setProcessChannelMode(QProcess::MergedChannels);

    connect(process, &QProcess::readyReadStandardOutput, this,
            [this, process] { appendInstallLog(process->readAllStandardOutput()); });

    // A snapshot's folder has no index.toml until packwiz writes one, and
    // "add" refuses to work on a pack without it. Phase 1 refreshes, 2 adds.
    process->setProperty("phase", needRefresh ? 1 : 2);

    auto startPhase = [process, packwiz, slug](int phase) {
        if (phase == 1)
            process->start(packwiz, { QStringLiteral("refresh") });
        else
            process->start(packwiz, { QStringLiteral("modrinth"), QStringLiteral("add"), slug,
                                      QStringLiteral("-y") });
    };

    connect(process, &QProcess::errorOccurred, this, [this, process, finish](QProcess::ProcessError error) {
        appendInstallLog(process->errorString().toUtf8() + '\n');
        if (error != QProcess::FailedToStart)
            return;
        m_install = nullptr;
        process->deleteLater();
        setStatus(tr("Не удалось запустить packwiz: %1").arg(process->errorString()), theme::Err);
        finish(false, process->errorString());
    });

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, startPhase, finish](int code, QProcess::ExitStatus) {
                const int phase = process->property("phase").toInt();
                if (code != 0) {
                    m_install = nullptr;
                    process->deleteLater();
                    setStatus(tr("packwiz остановился с кодом %1 — смотри лог ниже.").arg(code), theme::Err);
                    finish(false, tr("packwiz остановился с кодом %1").arg(code));
                    return;
                }
                if (phase == 1) {
                    process->setProperty("phase", 2);
                    startPhase(2);
                    return;
                }
                m_install = nullptr;
                process->deleteLater();
                scan();
                populate();
                buildPreview();
                loadClients();
                setStatus(tr("Мод установлен в сборку. Опубликуй её, когда будешь готов."), theme::Ok);
                finish(true, QString());
            });

    startPhase(needRefresh ? 1 : 2);
}

void BerryPublishPage::removeFromBuild(int index)
{
    if (index < 0 || index >= m_items.size())
        return;
    removeFromBuild(m_items[index].relPath, true);
}

bool BerryPublishPage::removeFromBuild(const QString& relPath, bool confirm)
{
    if (m_build.isEmpty() || m_publishing || relPath.isEmpty())
        return false;
    const QString root = buildRoot();
    QStringList targets{ QDir(root).filePath(relPath) };
    // A mod in the pack is a metafile plus the jar it points at: removing only
    // the metafile would leave the jar behind and packwiz would still see it.
    if (relPath.endsWith(QLatin1String(".pw.toml"))) {
        QFile meta(targets.first());
        if (meta.open(QIODevice::ReadOnly)) {
            const QString jar = field(QString::fromUtf8(meta.readAll()), QStringLiteral("filename"));
            if (!jar.isEmpty())
                targets << QDir(root).filePath(QStringLiteral("mods/") + jar);
        }
    }
    if (!QFileInfo::exists(targets.first())) {
        setStatus(tr("Файла нет в снапшоте: %1").arg(relPath), theme::Warn);
        return false;
    }
    if (confirm) {
        const auto answer = QMessageBox::question(
            this, tr("Убрать из сборки"),
            tr("«%1» будет удалён из снапшота %2. Пак и игроки не изменятся, пока снапшот не опубликован.")
                .arg(QFileInfo(relPath).fileName(), m_build),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return false;
    }
    for (const QString& path : targets) {
        if (QFileInfo::exists(path) && !QFile::remove(path)) {
            setStatus(tr("Не удалось удалить %1: файл занят.").arg(QDir::toNativeSeparators(path)), theme::Err);
            return false;
        }
    }
    scan();
    populate();
    buildPreview();
    loadClients();
    setStatus(tr("Убрано из снапшота: %1").arg(QFileInfo(relPath).fileName()), theme::Muted);
    return true;
}

QString BerryPublishPage::scriptLog() const
{
    return m_log ? m_log->toPlainText() : QString();
}

QString BerryPublishPage::reviewOperation(const QString& spec)
{
    const QStringList parts = spec.split(QLatin1Char('|'));
    const QString action = parts.value(0);
    const QString first = parts.value(1);
    const QString second = parts.value(2);

    if (action == QLatin1String("add-file")) {
        QString error;
        if (addFileToBuild(second, first, &error))
            return QString();
        return error.isEmpty() ? tr("файл не добавлен") : error;
    }
    if (action == QLatin1String("download") || action == QLatin1String("modrinth")) {
        // The callback may arrive after the guard below gives up, so the wait
        // state lives on the heap and the callbacks keep it alive: capturing
        // stack references would touch dead memory on a slow download.
        struct Wait {
            QEventLoop loop;
            bool ok = false;
            bool finished = false;
            QString error;
        };
        auto wait = std::make_shared<Wait>();
        const auto done = [wait](bool success, const QString& message) {
            wait->ok = success;
            wait->error = message;
            wait->finished = true;
            wait->loop.quit();
        };
        if (action == QLatin1String("download"))
            downloadIntoBuild(second, first, done);
        else
            installFromModrinth(first, done);
        // packwiz downloads a jar and a network reply may take a while; the
        // guard keeps a hung host from turning the run into a hang.
        QTimer guard;
        guard.setSingleShot(true);
        guard.setInterval(180000);
        QObject::connect(&guard, &QTimer::timeout, this, [wait] { wait->loop.quit(); });
        guard.start();
        wait->loop.exec();
        if (!wait->finished)
            return tr("операция не ответила за 180 с");
        if (!wait->ok)
            return wait->error.isEmpty() ? tr("операция не сообщила результат") : wait->error;
        return QString();
    }
    if (action == QLatin1String("remove")) {
        if (removeFromBuild(first, false))
            return QString();
        return tr("файл не удалён");
    }
    if (action == QLatin1String("delete")) {
        if (first.isEmpty())
            return tr("не указан снапшот");
        return deleteSnapshot(first, false) ? QString() : tr("снапшот не удалён: %1").arg(first);
    }
    if (action == QLatin1String("work")) {
        if (first.isEmpty() || !QFileInfo::exists(QDir(snapshotsDir()).filePath(first)))
            return tr("снапшот не найден: %1").arg(first);
        workOnSnapshot(first);
        return QString();
    }
    if (action == QLatin1String("select")) {
        if (m_buildPick) {
            const int index = m_buildPick->findData(first);
            if (index < 0)
                return tr("снапшот не найден в списке: %1").arg(first);
            m_buildsLoading = true;
            m_buildPick->setCurrentIndex(index);
            m_buildsLoading = false;
        }
        selectBuild(first);
        return workingBuild() == first ? QString() : tr("сборка не переключилась");
    }
    if (action == QLatin1String("active") || action == QLatin1String("publish") ||
        action == QLatin1String("copy") || action == QLatin1String("snapshot")) {
        QStringList args;
        if (action == QLatin1String("active"))
            args = { QStringLiteral("-SetActive"), first };
        else if (action == QLatin1String("publish"))
            args = { QStringLiteral("-PushSnapshot"), first, QStringLiteral("-Side"),
                     second.isEmpty() ? QStringLiteral("both") : second };
        else if (action == QLatin1String("snapshot"))
            args = { QStringLiteral("-SnapshotNow") };
        else {
            args = { QStringLiteral("-CopySnapshot"), first };
            if (!second.isEmpty())
                args << QStringLiteral("-CopySnapshotName") << second;
        }
        runScript(args, tr("Проверочный запуск: %1").arg(args.join(QLatin1Char(' '))),
                  tr("Готово."), tr("Скрипт завершился с кодом %1."), false);
        if (m_selfTestMode)
            return QString();
        while (m_publishing) {
            QEventLoop loop;
            QTimer::singleShot(250, &loop, &QEventLoop::quit);
            loop.exec();
        }
        qInfo("review script %s exit=%d", qUtf8Printable(args.join(QLatin1Char(' '))), m_lastScriptExit);
        if (m_lastScriptExit != 0)
            return tr("скрипт завершился с кодом %1").arg(m_lastScriptExit);
        return QString();
    }
    return tr("неизвестная операция: %1").arg(action);
}

void BerryPublishPage::addToBuild()
{
    record(QStringLiteral("add"));
    if (m_selfTestMode || m_publishing)
        return;

    const QString root = buildRoot();
    if (root.isEmpty() || !QFileInfo::exists(QDir(root).filePath(QStringLiteral("pack.toml")))) {
        setStatus(tr("Сборка не найдена: проверь PACKWIZ_DIR в .env модуля разработчика."), theme::Err);
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Добавить в сборку"));
    dialog.setMinimumWidth(720);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(14, 14, 14, 12);
    layout->setSpacing(8);

    auto* title = new QLabel(m_build.isEmpty() ? tr("Куда: живой пак (PACKWIZ_DIR)")
                                               : tr("Куда: снапшот %1").arg(m_build),
                             &dialog);
    title->setFont(theme::ui(14, QFont::DemiBold));
    layout->addWidget(title);

    auto* where = new QLabel(QDir::toNativeSeparators(root), &dialog);
    where->setWordWrap(true);
    where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(where);

    auto* kindRow = new QHBoxLayout();
    kindRow->addWidget(new QLabel(tr("Что это:"), &dialog));
    auto* kind = new QComboBox(&dialog);
    kind->addItem(tr("Мод (mods)"), QStringLiteral("mods"));
    kind->addItem(tr("Ресурспак (resourcepacks)"), QStringLiteral("resourcepacks"));
    kind->addItem(tr("Шейдеры (shaderpacks)"), QStringLiteral("shaderpacks"));
    kindRow->addWidget(kind, 1);
    layout->addLayout(kindRow);

    auto* fileRow = new QHBoxLayout();
    auto* fileEdit = new QLineEdit(&dialog);
    fileEdit->setPlaceholderText(tr("Путь к .jar или .zip на диске"));
    auto* browse = new QPushButton(tr("Выбрать…"), &dialog);
    auto* addFile = new QPushButton(tr("Добавить файл"), &dialog);
    addFile->setObjectName(QStringLiteral("primary"));
    fileRow->addWidget(fileEdit, 1);
    fileRow->addWidget(browse);
    fileRow->addWidget(addFile);
    layout->addLayout(fileRow);

    auto* urlRow = new QHBoxLayout();
    auto* urlEdit = new QLineEdit(&dialog);
    urlEdit->setPlaceholderText(tr("Прямая ссылка https://… на .jar или .zip"));
    auto* download = new QPushButton(tr("Скачать"), &dialog);
    urlRow->addWidget(urlEdit, 1);
    urlRow->addWidget(download);
    layout->addLayout(urlRow);

    auto* modrinthRow = new QHBoxLayout();
    auto* slugEdit = new QLineEdit(&dialog);
    slugEdit->setPlaceholderText(tr("Modrinth: slug или ссылка на проект"));
    auto* modrinth = new QPushButton(tr("Установить с Modrinth"), &dialog);
    modrinthRow->addWidget(slugEdit, 1);
    modrinthRow->addWidget(modrinth);
    layout->addLayout(modrinthRow);

    auto* hint = new QLabel(tr("Файл копируется в папку сборки, и при публикации его получают игроки. "
                               "С Modrinth мод приходит вместе с метаданными packwiz, его можно потом обновлять "
                               "кнопкой «Обновить моды» в консоли. Чтобы заменить уже существующий файл, "
                               "достаточно выбрать файл с тем же именем."),
                            &dialog);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    layout->addWidget(hint);

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto* close = new QPushButton(tr("Закрыть"), &dialog);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(browse, &QPushButton::clicked, &dialog, [this, &dialog, fileEdit] {
        const QString path = QFileDialog::getOpenFileName(&dialog, tr("Файл для сборки"), QString(),
                                                          tr("Моды и паки (*.jar *.zip);;Все файлы (*.*)"));
        if (!path.isEmpty())
            fileEdit->setText(QDir::toNativeSeparators(path));
    });
    connect(addFile, &QPushButton::clicked, &dialog, [this, &dialog, fileEdit, kind] {
        const QString path = QDir::fromNativeSeparators(fileEdit->text().trimmed());
        if (path.isEmpty()) {
            fileEdit->setFocus();
            return;
        }
        if (addFileToBuild(path, kind->currentData().toString()))
            dialog.accept();
    });
    connect(download, &QPushButton::clicked, &dialog, [this, &dialog, urlEdit, kind] {
        const QString url = urlEdit->text().trimmed();
        if (url.isEmpty()) {
            urlEdit->setFocus();
            return;
        }
        dialog.accept();
        downloadIntoBuild(url, kind->currentData().toString());
    });
    connect(modrinth, &QPushButton::clicked, &dialog, [this, &dialog, slugEdit] {
        QString slug = slugEdit->text().trimmed();
        if (slug.isEmpty()) {
            slugEdit->setFocus();
            return;
        }
        // A pasted project link is fine too: the slug is its last path segment.
        if (slug.contains(QLatin1Char('/'))) {
            QStringList parts = slug.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            if (!parts.isEmpty())
                slug = parts.last();
            const int cut = slug.indexOf(QLatin1Char('?'));
            if (cut > 0)
                slug = slug.left(cut);
        }
        if (slug.isEmpty())
            return;
        dialog.accept();
        installFromModrinth(slug);
    });

    dialog.exec();
}

void BerryPublishPage::snapshotNow()
{
    if (m_publishing || m_devToolsDir.isEmpty())
        return;
    if (m_instance && m_instance->isRunning()) {
        setStatus(tr("Закрой Minecraft: снимок копирует файлы сборки."), theme::Warn);
        return;
    }

    QStringList args{ QStringLiteral("-Backup") };
    args += instanceScriptArgs();
    runScript(args, tr("Создаю снимок инстанса…"),
              tr("Снимок готов — откатиться к нему можно в «Бекапах»."),
              tr("Снимок остановился с кодом %1 — смотри лог ниже."), false);
}

void BerryPublishPage::restoreBackup(const QString& name)
{
    if (m_publishing || m_devToolsDir.isEmpty())
        return;
    if (m_instance && m_instance->isRunning()) {
        setStatus(tr("Закрой Minecraft: бекап нельзя развернуть на ходу."), theme::Warn);
        return;
    }

    QStringList args{ QStringLiteral("-Restore"), name };
    args += instanceScriptArgs();
    runScript(args, tr("Восстанавливаю бекап %1…").arg(name),
              tr("Бекап развёрнут. Проверь сборку и публикуй заново."),
              tr("Восстановление остановилось с кодом %1 — смотри лог ниже."), true);
}

void BerryPublishPage::publish()
{
    if (m_devToolsDir.isEmpty()) {
        setStatus(tr("Модуль разработчика не установлен."), theme::Warn);
        return;
    }
    if (m_publishing)
        return;

    // A snapshot is published as it stands: its files were edited in place, so
    // nothing is collected from the instance and no selection is applied.
    if (!m_build.isEmpty()) {
        pushSnapshot(m_build, QStringLiteral("both"));
        return;
    }

    // push.py copies jars and configs out of the instance; doing that while the
    // game holds them open either fails half-way or publishes a mixed state.
    if (m_instance && m_instance->isRunning()) {
        setStatus(tr("Закрой Minecraft: файлы сборки нельзя менять на ходу."), theme::Warn);
        return;
    }
    if (m_packRoot.isEmpty() || !QFileInfo::exists(QDir(m_packRoot).filePath(QStringLiteral("pack.toml")))) {
        setStatus(tr("Пак не найден: проверь PACKWIZ_DIR в .env модуля разработчика — публиковать некуда."), theme::Err);
        return;
    }

    if (!writeSelection()) {
        setStatus(tr("Не удалось сохранить выбор. Проверь папку модуля разработчика."), theme::Err);
        return;
    }

    runScript({ QStringLiteral("-Selection"), QDir::toNativeSeparators(m_selectionPath) },
              tr("Публикую… Это может занять пару минут."),
              tr("Готово. Игроки получат обновление при следующем запуске."),
              tr("Публикация остановилась с кодом %1 — смотри лог ниже."), true);
}

void BerryPublishPage::record(const QString& id)
{
    // Only the module's self-test reads this; a normal session keeps nothing.
    if (m_selfTestMode)
        m_selfTestLog.append(id);
}

void BerryPublishPage::setSelfTest(bool on)
{
    m_selfTestMode = on;
    m_selfTestLog.clear();
}

void BerryPublishPage::focusFileList()
{
    if (m_tabs)
        m_tabs->setCurrentIndex(0);
    if (m_tree)
        m_tree->setFocus(Qt::ShortcutFocusReason);
}

void BerryPublishPage::setSearchText(const QString& text)
{
    if (m_search)
        m_search->setText(text);
}

QString BerryPublishPage::searchText() const
{
    return m_search ? m_search->text() : QString();
}

void BerryPublishPage::openPath(const QString& path)
{
    if (path.isEmpty())
        return;
    if (m_selfTestMode) {
        record(QStringLiteral("open:") + QDir::fromNativeSeparators(path));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void BerryPublishPage::refreshAll()
{
    record(QStringLiteral("refresh"));
    if (m_publishing)
        return;
    loadState();
    refreshBuilds();
    updateSnapshotsButton();
    scan();
    populate();
    loadClients();
    buildPreview();
    refreshReleases();
    const int snapshots = (m_releaseServer ? m_releaseServer->topLevelItemCount() : 0) +
                          (m_releaseClient ? m_releaseClient->topLevelItemCount() : 0);
    setStatus(tr("Обновлено: файлов %1, снимков публикаций %2.").arg(m_items.size()).arg(snapshots), theme::Muted);
}

void BerryPublishPage::focusSearch()
{
    record(QStringLiteral("find"));
    if (!m_search || !m_tabs)
        return;
    m_tabs->setCurrentIndex(0);
    m_search->setFocus(Qt::ShortcutFocusReason);
    m_search->selectAll();
}

void BerryPublishPage::showBackups()
{
    record(QStringLiteral("backups"));
    if (m_selfTestMode)
        return;
    openBackups();
}

void BerryPublishPage::showSnapshots()
{
    record(QStringLiteral("snapshots"));
    if (m_selfTestMode)
        return;
    openSnapshots();
}

void BerryPublishPage::showConsole()
{
    record(QStringLiteral("console"));
    if (m_selfTestMode)
        return;
    // The page exists only with the developer module; keep the check here as
    // well so the console cannot be opened without it.
    if (m_devToolsDir.isEmpty()) {
        setStatus(tr("Модуль разработчика не установлен."), theme::Warn);
        return;
    }
    DevConsole window(m_devToolsDir, buildRoot(), this);
    window.exec();
}

void BerryPublishPage::publishAll()
{
    record(QStringLiteral("publish"));
    publish();
}

void BerryPublishPage::publishServer()
{
    record(QStringLiteral("publishServer"));
    pushSide(QStringLiteral("server"));
}

void BerryPublishPage::publishClient()
{
    record(QStringLiteral("publishClient"));
    pushSide(QStringLiteral("client"));
}

QStringList BerryPublishPage::tabTitles() const
{
    QStringList titles;
    if (!m_tabs)
        return titles;
    for (int index = 0; index < m_tabs->count(); ++index)
        titles << m_tabs->tabText(index);
    return titles;
}

bool BerryPublishPage::escape()
{
    if (m_search && !m_search->text().isEmpty()) {
        m_search->clear();
        if (m_tree)
            m_tree->setFocus(Qt::ShortcutFocusReason);
        return true;
    }
    return false;
}

QString BerryPublishPage::packVersion() const
{
    QFile file(QDir(buildRoot()).filePath(QStringLiteral("pack.toml")));
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    return field(QString::fromUtf8(file.readAll()), QStringLiteral("version"));
}

void BerryPublishPage::toggleCurrentRow()
{
    record(QStringLiteral("space"));
    if (m_selfTestMode)
        return;
    if (!m_tree || m_publishing)
        return;
    QTreeWidgetItem* row = m_tree->currentItem();
    if (!row)
        return;
    const int index = row->data(0, Qt::UserRole).toInt();
    if (index < 0) {
        // A folder heading: one press covers every file inside it.
        setGroupSelected(row, row->checkState(0) != Qt::Checked);
        buildPreview();
        return;
    }
    if (index >= m_items.size() || m_items[index].locked)
        return;
    // The itemChanged handler already stores the tick and updates the folder
    // heading; only the diff needs recalculating.
    const bool next = row->checkState(0) != Qt::Checked;
    row->setCheckState(0, next ? Qt::Checked : Qt::Unchecked);
    buildPreview();
}

void BerryPublishPage::stopRunning()
{
    record(QStringLiteral("stop"));
    if (!m_publishing || !m_process)
        return;
    if (m_selfTestMode)
        return;
    m_stopped = true;
    appendLog(tr("\nОстановлено вручную.\n"));
    setStatus(tr("Останавливаю скрипт…"), theme::Warn);
#ifdef Q_OS_WIN
    // push.ps1 starts python as a child: killing only the shell would leave the
    // upload running, so the whole process tree is ended.
    const qint64 pid = m_process->processId();
    if (pid > 0) {
        QProcess::execute(QStringLiteral("taskkill"), { QStringLiteral("/PID"), QString::number(pid),
                                                        QStringLiteral("/T"), QStringLiteral("/F") });
    } else {
        m_process->kill();
    }
#else
    m_process->kill();
#endif
}

QStringList BerryPublishPage::instanceScriptArgs() const
{
    if (m_gameRoot.isEmpty())
        return {};
    return { QStringLiteral("-Instance"),
             QDir::toNativeSeparators(QFileInfo(m_gameRoot).dir().absolutePath()) };
}

void BerryPublishPage::setBusy(bool busy)
{
    m_publishing = busy;
    if (m_confirm)
        m_confirm->setEnabled(!busy);
    if (m_all)
        m_all->setEnabled(!busy);
    if (m_none)
        m_none->setEnabled(!busy);
    if (m_pushServer)
        m_pushServer->setEnabled(!busy);
    if (m_pushClient)
        m_pushClient->setEnabled(!busy);
    if (m_snapshots)
        m_snapshots->setEnabled(!busy);
    if (m_buildPick)
        m_buildPick->setEnabled(!busy);
    if (m_addToBuild)
        m_addToBuild->setEnabled(!busy && !buildRoot().isEmpty());

    if (busy) {
        if (m_publish)
            m_publish->setEnabled(false);
        if (m_stop) {
            m_stop->show();
            m_stop->setEnabled(true);
        }
        emit busyChanged(true);
        return;
    }
    if (m_stop)
        m_stop->hide();
    refreshSummary();
    updateBackupsButton();
    updateSnapshotsButton();
    // A publish also marks a snapshot as the live build, so the picker and its
    // "у игроков" mark are read again as soon as the script ends.
    refreshBuilds();
    // A side push changes what is live, so both lists and the current-build
    // line are read again as soon as the script ends.
    refreshReleases();
    emit busyChanged(false);
}

void BerryPublishPage::runScript(const QStringList& scriptArgs, const QString& startText,
                                 const QString& successText, const QString& failureText, bool rescan)
{
    const QString script = QDir(m_devToolsDir).filePath(QStringLiteral("push.ps1"));
    if (!QFileInfo::exists(script)) {
        setStatus(tr("Не найден push.ps1 модуля разработчика."), theme::Err);
        return;
    }

    // Self-test: the script would publish and upload for real, so only the
    // call itself is recorded. Everything up to this point (checks, status
    // text, busy state) already ran.
    if (m_selfTestMode) {
        record(QStringLiteral("script:") + scriptArgs.join(QLatin1Char(' ')));
        setStatus(tr("self-test: %1").arg(scriptArgs.join(QLatin1Char(' '))), theme::Muted);
        return;
    }

    setBusy(true);
    m_lastScriptExit = -1;
    // The log sits under the tabs, so the author keeps watching the list he
    // pushed from instead of being thrown back to «Файлы».
    m_log->clear();
    m_log->show();
    appendLog(startText + QLatin1Char('\n'));
    setStatus(startText, theme::Muted);

    auto* process = new QProcess(this);
    m_process = process;
    m_stopped = false;
    process->setWorkingDirectory(m_devToolsDir);
    process->setProcessChannelMode(QProcess::MergedChannels);

    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        appendLog(QString::fromLocal8Bit(process->readAllStandardOutput()));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        appendLog(process->errorString() + QLatin1Char('\n'));
        // A FailedToStart never emits finished(), so the page is released here.
        if (error != QProcess::FailedToStart)
            return;
        m_process = nullptr;
        m_lastScriptExit = -2;
        setBusy(false);
        setStatus(tr("Не удалось запустить скрипт: %1").arg(process->errorString()), theme::Err);
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, successText, failureText, rescan](int code, QProcess::ExitStatus) {
                m_process = nullptr;
                m_lastScriptExit = code;
                setBusy(false);
                if (m_stopped) {
                    // The author stopped it on purpose, so the exit code is
                    // not a failure to report; what may have changed is.
                    m_stopped = false;
                    setStatus(tr("Остановлено вручную. Пак мог измениться частично — проверь «Предпросмотр»."),
                              theme::Warn);
                    refreshReleases();
                    if (rescan) {
                        scan();
                        populate();
                        buildPreview();
                        loadClients();
                    }
                    process->deleteLater();
                    return;
                }
                if (code != 0) {
                    setStatus(failureText.arg(code), theme::Err);
                    process->deleteLater();
                    return;
                }
                setStatus(successText, theme::Ok);
                appendLog(tr("\nГотово.\n"));
                refreshReleases();
                if (rescan) {
                    scan();
                    populate();
                    buildPreview();
                    // berry-clients.json may have been rewritten by the push.
                    loadClients();
                }
                process->deleteLater();
            });

    QStringList args{ QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"),
                      QStringLiteral("Bypass"), QStringLiteral("-File"),
                      QDir::toNativeSeparators(script) };
    args += scriptArgs;
    process->start(QStringLiteral("powershell.exe"), args);
}

}  // namespace berry
