// SPDX-License-Identifier: GPL-3.0-only
/*
 *  BerryTrip Launcher - single server build of Prism Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 */

#include "BerryPublishPage.h"

#include "BerryTheme.h"
#include "DevConsole.h"

#include "Application.h"
#include "minecraft/MinecraftInstance.h"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QTabWidget>
#include <QTextCursor>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "berry/BerryAuth.h"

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

}  // namespace

QString BerryPublishPage::developeDir()
{
    QStringList candidates;
    const QString custom = qEnvironmentVariable("BERRY_DEVELOPE_DIR");
    if (!custom.isEmpty())
        candidates << custom;
    candidates << QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("develope"));
    const QString exe = QCoreApplication::applicationDirPath();
    candidates << QDir(exe).filePath(QStringLiteral("develope"));
    candidates << QDir(exe + QStringLiteral("/../..")).absolutePath() + QStringLiteral("/develope");
    candidates << QDir(exe + QStringLiteral("/../../..")).absolutePath() + QStringLiteral("/develope");
    for (const QString& dir : candidates) {
        if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("push.ps1"))))
            return dir;
    }
    return QString();
}

BerryPublishPage::BerryPublishPage(MinecraftInstance* instance, QWidget* parent)
    : QWidget(parent), m_instance(instance), m_gameRoot(instance ? instance->gameRoot() : QString())
{
    m_developeDir = developeDir();
    m_owner = berry::ownerTokenPresent();
    m_packRoot = envValue(m_developeDir, QStringLiteral("PACKWIZ_DIR"));
    if (m_packRoot.isEmpty() && !m_gameRoot.isEmpty())
        m_packRoot = QDir(m_gameRoot).filePath(QStringLiteral("packwiz"));
    m_publishRoot = envValue(m_developeDir, QStringLiteral("PUBLISH_DIR"));

    loadState();

    // The editor window is shared with Prism's console and restores whatever
    // size it had; give the publish page enough room for its table.
    setMinimumSize(900, 520);

    buildUi();
    scan();
    populate();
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
    // Only the owner's account on a checkout with the publishing script gets
    // this page: publishing pushes the pack and uploads jars to the server.
    return m_owner && !m_developeDir.isEmpty();
}

void BerryPublishPage::openedImpl()
{
    if (m_publishing)
        return;

    // The developer may have added or removed files on the other pages of this
    // window, so rescan. The ticks themselves live in .publish-state.json and
    // survive both this rescan and a launcher restart.
    loadState();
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
    if (m_developeDir.isEmpty())
        return QString();
    return QDir(m_developeDir).filePath(QStringLiteral(".publish-state.json"));
}

QString BerryPublishPage::backupsDir() const
{
    if (m_developeDir.isEmpty())
        return QString();
    return QDir(m_developeDir).filePath(QStringLiteral("backups"));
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
    for (auto& item : m_items)
        item.selected = m_overrides.value(item.relPath, defaultSelected(item));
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

void BerryPublishPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 8, 0, 8);
    root->setSpacing(10);

    auto* intro = new QLabel(tr("Этот инстанс — твой личный. В сборку для игроков попадает только отдельная "
                                 "папка публикации (PUBLISH_DIR в develope/.env), поэтому твои конфиги не уезжают "
                                 "к другим. Моды с Modrinth и CurseForge игроки скачивают сами; локальные jar "
                                 "дополнительно загружаются на сервер.\n"
                                 "Список собран по папкам: галочка на папке отмечает все файлы в ней. "
                                 "Галочки запоминаются в develope/.publish-state.json, перед каждой публикацией "
                                 "создаётся бекап инстанса."),
                             this);
    intro->setWordWrap(true);
    intro->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    root->addWidget(intro);

    // Where the publish will write. A wrong PACKWIZ_DIR is the most common
    // reason publishing "does nothing", so it is visible without opening .env.
    auto* contextRow = new QHBoxLayout();
    contextRow->setSpacing(8);
    m_context = new QLabel(this);
    m_context->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Dim.name()));
    m_context->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_context->setText(m_packRoot.isEmpty()
                           ? tr("Пак не найден — проверь PACKWIZ_DIR в develope/.env")
                           : tr("Пак: %1").arg(QDir::toNativeSeparators(m_packRoot)));
    if (!m_gameRoot.isEmpty())
        m_context->setToolTip(tr("Инстанс: %1").arg(QDir::toNativeSeparators(m_gameRoot)));
    contextRow->addWidget(m_context, 1);

    auto* refresh = new QPushButton(tr("Обновить список"), this);
    refresh->setFixedHeight(30);
    refresh->setToolTip(tr("Перечитать файлы инстанса и пака, не закрывая редактор"));
    connect(refresh, &QPushButton::clicked, this, [this] {
        loadState();
        scan();
        populate();
        buildPreview();
        setStatus(tr("Список обновлён: %1 файлов.").arg(m_items.size()), theme::Muted);
    });
    contextRow->addWidget(refresh);

    auto* packFolder = new QPushButton(tr("Пак"), this);
    packFolder->setFixedHeight(30);
    packFolder->setToolTip(tr("Открыть папку packwiz"));
    connect(packFolder, &QPushButton::clicked, this, [this] {
        if (!m_packRoot.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_packRoot));
    });
    contextRow->addWidget(packFolder);

    auto* instanceFolder = new QPushButton(tr("Инстанс"), this);
    instanceFolder->setFixedHeight(30);
    instanceFolder->setToolTip(tr("Открыть папку minecraft инстанса"));
    connect(instanceFolder, &QPushButton::clicked, this, [this] {
        if (!m_gameRoot.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_gameRoot));
    });
    contextRow->addWidget(instanceFolder);
    root->addLayout(contextRow);

    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(buildFilesPage(), tr("Файлы"));
    m_tabs->addTab(buildClientsPage(), tr("Клиентские"));
    m_tabs->addTab(buildPreviewPage(), tr("Предпросмотр"));
    m_tabs->setCurrentIndex(qBound(0, m_savedTab, m_tabs->count() - 1));
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_populating)
            return;
        m_savedTab = index;
        saveState();
    });
    root->addWidget(m_tabs, 1);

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

    auto* footer = new QHBoxLayout();
    footer->setSpacing(8);
    m_backups = new QPushButton(tr("Бекапы"), this);
    m_backups->setFixedHeight(34);
    m_backups->setToolTip(tr("Снимки инстанса: создаются перед публикацией, можно сделать и вручную"));
    connect(m_backups, &QPushButton::clicked, this, &BerryPublishPage::openBackups);
    footer->addWidget(m_backups);
    updateBackupsButton();

    auto* console = new QPushButton(tr("Консоль"), this);
    console->setFixedHeight(34);
    console->setToolTip(tr("Команды packwiz в папке сборки: скачать мод, обновить пак."));
    connect(console, &QPushButton::clicked, this, [this] {
        // The page itself is owner-only; keep the check here as well so the
        // console cannot be reached from a build where the page was forced open.
        if (!m_owner) {
            setStatus(tr("Консоль открывается только с аккаунта владельца сборки."), theme::Warn);
            return;
        }
        DevConsole window(m_developeDir, m_packRoot, this);
        window.exec();
    });
    footer->addWidget(console);
    footer->addStretch(1);

    m_publish = new QPushButton(tr("Опубликовать"), this);
    m_publish->setObjectName(QStringLiteral("primary"));
    m_publish->setFixedHeight(34);
    footer->addWidget(m_publish);
    root->addLayout(footer);

    connect(m_category, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_populating)
            return;
        m_savedCategory = index;
        populate();
    });
    connect(m_search, &QLineEdit::textChanged, this, [this] { populate(); });
    // Folder headings keep their open/closed state across restarts and across
    // repopulating the tree, so a search or a filter does not lose the author's
    // place.
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* row) {
        if (m_populating || !row || row->parent())
            return;
        m_expandedFolded.insert(row->text(0), true);
        saveState();
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* row) {
        if (m_populating || !row || row->parent())
            return;
        m_expandedFolded.insert(row->text(0), false);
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
    m_search->setPlaceholderText(tr("Поиск по файлам…"));
    m_search->setClearButtonEnabled(true);
    searchRow->addWidget(m_search, 1);
    layout->addLayout(searchRow);

    auto* pushRow = new QHBoxLayout();
    pushRow->setSpacing(12);
    auto* pushLabel = new QLabel(tr("Пушить:"), page);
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
    m_tree->setMinimumHeight(180);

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
    splitter->setSizes({ 520, 110 });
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

    const QString path = m_packRoot.isEmpty() ? QString() : QDir(m_packRoot).filePath(QStringLiteral("berry-clients.json"));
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
        const QDir modsDir(QDir(m_packRoot).filePath(QStringLiteral("mods")));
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
    const QString packToml = m_packRoot.isEmpty() ? QString() : QDir(m_packRoot).filePath(QStringLiteral("pack.toml"));
    if (!QFileInfo::exists(packToml)) {
        if (m_clientStatus)
            m_clientStatus->setText(tr("Пак не найден — проверь PACKWIZ_DIR в develope/.env"));
        return;
    }

    const QString path = QDir(m_packRoot).filePath(QStringLiteral("berry-clients.json"));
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

void BerryPublishPage::scan()
{
    m_items.clear();
    if (m_gameRoot.isEmpty() || !QFileInfo::exists(m_gameRoot))
        return;

    scanMods();
    scanResources();
    scanConfigs();
    scanEmotes();
    scanClientFiles();
    applyState();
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

    // A missing pack still lets the author see the instance's own jars: that is
    // how a new pack is started, and an empty list looked like a broken page.
    const bool hasPack = !m_packRoot.isEmpty() && QFileInfo::exists(QDir(m_packRoot).filePath(QStringLiteral("pack.toml")));
    if (hasPack) {
        const QDir packMods(QDir(m_packRoot).filePath(QStringLiteral("mods")));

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
    const bool hasPublishDir = !m_publishRoot.isEmpty() && QFileInfo::exists(m_publishRoot);
    const QDir published(m_publishRoot);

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
    const QDir published(m_publishRoot);
    const bool hasPublishDir = !m_publishRoot.isEmpty() && published.exists();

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
    const bool hasPublishDir = !m_publishRoot.isEmpty() && QFileInfo::exists(m_publishRoot);
    const QDir published(m_publishRoot);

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
            const bool serverOnly = item.category == Mods && (item.locked || item.side == QLatin1String("server"));
            const bool reachesClient = item.category != Mods
                                       || item.side == QLatin1String("client")
                                       || item.autoDownload;
            if (serverOnly)
                continue;
            if (reachesClient)
                ++clientOnly;
            ++toServer;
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
    m_publish->setEnabled(selected > 0 && !blocked && !m_publishing && m_owner && !m_developeDir.isEmpty());
    m_publish->setText(tr("Опубликовать (%1)").arg(selected));
    m_publish->setToolTip(tr("develope/push.ps1: обновит пак, архивы новой установки и сервер"));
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
            description = tr("Файл попадёт в пак и в instance.zip: обновится у всех и распакуется у новых игроков. "
                             "Снятая галочка не удаляет старую версию из пака.");
            break;
        case Configs:
            description = tr("Файл попадёт в пак и в configs.zip: обновится у всех и распакуется у новых игроков. "
                             "Снятая галочка не удаляет старую версию из пака.");
            break;
        case Emotes:
            description = tr("Эмоция и её иконка попадут в пак и скачаются игрокам при обновлении. "
                             "Снятая галочка не удаляет старую версию из пака.");
            break;
        case ClientFiles:
            description = tr("Файл попадёт в пак и в instance.zip.");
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
    const QDir pack(m_packRoot);
    const QDir game(m_gameRoot);
    const bool hasPack = !m_packRoot.isEmpty() && QFileInfo::exists(pack.filePath(QStringLiteral("pack.toml")));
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
                item.where = tr("Пак + архивы новой установки");
                break;
            case ClientFiles:
                item.where = tr("Пак + instance.zip");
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
                                  "Архивы нужны только новым установкам, локальные jar дополнительно уходят на сервер."));
        m_previewHint->setStyleSheet(QStringLiteral("color: %1;").arg(theme::Muted.name()));
    }
}

bool BerryPublishPage::writeSelection()
{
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

    const QDir dir(m_developeDir.isEmpty() ? QDir::tempPath() : m_developeDir);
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
        setStatus(tr("Бекапы доступны только в dev-установке с папкой develope."), theme::Warn);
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
    connect(openFolder, &QPushButton::clicked, &dialog, [root] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(root));
    });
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

void BerryPublishPage::snapshotNow()
{
    if (m_publishing || m_developeDir.isEmpty())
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
    if (m_publishing || m_developeDir.isEmpty())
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
    if (!m_owner) {
        setStatus(tr("Публикация доступна только аккаунту владельца сборки."), theme::Warn);
        return;
    }
    if (m_publishing || m_developeDir.isEmpty())
        return;

    // push.py copies jars and configs out of the instance; doing that while the
    // game holds them open either fails half-way or publishes a mixed state.
    if (m_instance && m_instance->isRunning()) {
        setStatus(tr("Закрой Minecraft: файлы сборки нельзя менять на ходу."), theme::Warn);
        return;
    }
    if (m_packRoot.isEmpty() || !QFileInfo::exists(QDir(m_packRoot).filePath(QStringLiteral("pack.toml")))) {
        setStatus(tr("Пак не найден: проверь PACKWIZ_DIR в develope/.env — публиковать некуда."), theme::Err);
        return;
    }

    if (!writeSelection()) {
        setStatus(tr("Не удалось сохранить выбор. Проверь папку develope."), theme::Err);
        return;
    }

    runScript({ QStringLiteral("-Selection"), QDir::toNativeSeparators(m_selectionPath) },
              tr("Публикую… Это может занять пару минут."),
              tr("Готово. Игроки получат обновление при следующем запуске."),
              tr("Публикация остановилась с кодом %1 — смотри лог ниже."), true);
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

    if (busy) {
        if (m_publish)
            m_publish->setEnabled(false);
        return;
    }
    refreshSummary();
    updateBackupsButton();
}

void BerryPublishPage::runScript(const QStringList& scriptArgs, const QString& startText,
                                 const QString& successText, const QString& failureText, bool rescan)
{
    const QString script = QDir(m_developeDir).filePath(QStringLiteral("push.ps1"));
    if (!QFileInfo::exists(script)) {
        setStatus(tr("Не найден develope/push.ps1."), theme::Err);
        return;
    }

    setBusy(true);
    if (m_tabs)
        m_tabs->setCurrentIndex(0);
    m_log->clear();
    m_log->show();
    appendLog(startText + QLatin1Char('\n'));
    setStatus(startText, theme::Muted);

    auto* process = new QProcess(this);
    process->setWorkingDirectory(m_developeDir);
    process->setProcessChannelMode(QProcess::MergedChannels);

    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        appendLog(QString::fromLocal8Bit(process->readAllStandardOutput()));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        appendLog(process->errorString() + QLatin1Char('\n'));
        // A FailedToStart never emits finished(), so the page is released here.
        if (error != QProcess::FailedToStart)
            return;
        setBusy(false);
        setStatus(tr("Не удалось запустить скрипт: %1").arg(process->errorString()), theme::Err);
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, successText, failureText, rescan](int code, QProcess::ExitStatus) {
                setBusy(false);
                if (code != 0) {
                    setStatus(failureText.arg(code), theme::Err);
                    process->deleteLater();
                    return;
                }
                setStatus(successText, theme::Ok);
                appendLog(tr("\nГотово.\n"));
                if (rescan) {
                    scan();
                    populate();
                    buildPreview();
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
