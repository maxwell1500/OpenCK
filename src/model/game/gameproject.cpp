#include "gameproject.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QSettings>

namespace
{

const QString kRecentGroupKey = QStringLiteral("RecentProjects");
const QString kRecentEntriesKey = QStringLiteral("entries");

QString schemaToKey(GameFormat::Game format)
{
    switch (format)
    {
    case GameFormat::Game::Morrowind:
        return QStringLiteral("Morrowind");
    case GameFormat::Game::Oblivion:
        return QStringLiteral("Oblivion");
    case GameFormat::Game::Skyrim:
        return QStringLiteral("Skyrim");
    case GameFormat::Game::Fallout4:
        return QStringLiteral("Fallout4");
    case GameFormat::Game::Starfield:
        return QStringLiteral("Starfield");
    case GameFormat::Game::Unknown:
    default:
        return QStringLiteral("Unknown");
    }
}

GameFormat::Game schemaFromKey(const QString& key)
{
    const QString k = key.trimmed().toLower();
    if (k == QLatin1String("morrowind") || k == QLatin1String("tes3")
        || k == QLatin1String("morrowind (tes3)"))
    {
        return GameFormat::Game::Morrowind;
    }
    if (k == QLatin1String("oblivion") || k == QLatin1String("tes4"))
        return GameFormat::Game::Oblivion;
    if (k == QLatin1String("skyrim") || k == QLatin1String("tes5")
        || k == QLatin1String("skyrimse") || k == QLatin1String("skyrimle")
        || k == QLatin1String("skyrim (le/se/ae)"))
    {
        return GameFormat::Game::Skyrim;
    }
    if (k == QLatin1String("fallout4") || k == QLatin1String("fo4")
        || k == QLatin1String("fallout 4"))
    {
        return GameFormat::Game::Fallout4;
    }
    if (k == QLatin1String("starfield") || k == QLatin1String("sf"))
        return GameFormat::Game::Starfield;
    return GameFormat::Game::Unknown;
}

QString normalizeGenre(const QString& genre)
{
    const QString g = genre.trimmed().toLower();
    if (g == QLatin1String("rpg") || g == QLatin1String("shooter")
        || g == QLatin1String("hybrid"))
    {
        return g;
    }
    return QStringLiteral("rpg");
}

QString resolveRelativeToDataDir(const QString& dataDir, const QString& filePath)
{
    const QString trimmed = filePath.trimmed();
    if (trimmed.isEmpty())
        return QString();
    const QFileInfo fi(trimmed);
    if (fi.isAbsolute())
        return QDir::cleanPath(QDir::fromNativeSeparators(trimmed));
    if (dataDir.trimmed().isEmpty())
        return QDir::cleanPath(QDir::fromNativeSeparators(trimmed));
    return QDir::cleanPath(QDir(dataDir).filePath(trimmed));
}

} // namespace

// ---------------------------------------------------------------------------
// GameProject
// ---------------------------------------------------------------------------

QString GameProject::defaultManifestPath(const QString& projectDir)
{
    if (projectDir.trimmed().isEmpty())
        return QString();
    return QDir::cleanPath(QDir(projectDir).filePath(QStringLiteral("project.json")));
}

QString GameProject::scriptRuntimeNotice(GameFormat::Game format)
{
    switch (format)
    {
    case GameFormat::Game::Morrowind:
        return QStringLiteral(
            "TES3/Morrowind schema executes scripts directly in the live ObScript::VM "
            "(Papyrus::VM is not used by Morrowind-era plugins).");
    case GameFormat::Game::Oblivion:
        return QStringLiteral(
            "Oblivion schema executes gameplay scripts directly in the live ObScript::VM "
            "(Papyrus::VM is not used by Oblivion-era plugins).");
    case GameFormat::Game::Skyrim:
        return QStringLiteral(
            "Skyrim schema executes compiled Papyrus scripts in the live Papyrus::VM; "
            "legacy console and condition expressions are handled by ObScript::VM.");
    case GameFormat::Game::Fallout4:
        return QStringLiteral(
            "Fallout 4 schema executes compiled Papyrus scripts in the live Papyrus::VM; "
            "legacy console and condition expressions are handled by ObScript::VM.");
    case GameFormat::Game::Starfield:
        return QStringLiteral(
            "Starfield schema executes compiled Papyrus scripts in the live Papyrus::VM; "
            "legacy console and condition expressions are handled by ObScript::VM.");
    case GameFormat::Game::Unknown:
    default:
        return QStringLiteral(
            "Select a schema to view live script runtime details "
            "(ObScript::VM for Morrowind/Oblivion; Papyrus::VM + ObScript::VM for Skyrim/Fallout 4/Starfield).");
    }
}

QString GameProject::resolvedPluginPath() const
{
    return resolveRelativeToDataDir(workspaceDataDir, pluginFileName);
}

QJsonObject GameProject::toJsonObject() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("formatVersion"), formatVersion > 0 ? formatVersion : 1);
    obj.insert(QStringLiteral("title"), title);
    obj.insert(QStringLiteral("slug"), slug);
    obj.insert(QStringLiteral("author"), author);
    obj.insert(QStringLiteral("version"), version.isEmpty() ? QStringLiteral("1.0.0") : version);
    obj.insert(QStringLiteral("schemaFormat"), schemaToKey(schemaFormat));
    obj.insert(QStringLiteral("schemaName"),
               schemaName.isEmpty() ? GameFormat::gameName(schemaFormat) : schemaName);
    obj.insert(QStringLiteral("genre"), normalizeGenre(genre));
    obj.insert(QStringLiteral("workspaceDataDir"), workspaceDataDir);
    obj.insert(QStringLiteral("pluginFileName"), pluginFileName);
    obj.insert(QStringLiteral("startCell"), startCell);
    obj.insert(QStringLiteral("exportOutputDir"), exportOutputDir);
    obj.insert(QStringLiteral("customIconPath"), customIconPath);
    obj.insert(QStringLiteral("customSplashPath"), customSplashPath);

    QJsonArray mods;
    for (const QString& mod : modPlugins)
    {
        if (!mod.trimmed().isEmpty())
            mods.append(mod.trimmed());
    }
    obj.insert(QStringLiteral("modPlugins"), mods);
    return obj;
}

bool GameProject::fromJsonObject(const QJsonObject& obj,
                                 GameProject* out,
                                 QString* errorOut)
{
    if (!out)
    {
        if (errorOut)
            *errorOut = QStringLiteral("Output project pointer is null.");
        return false;
    }

    GameProject proj;
    if (obj.contains(QStringLiteral("formatVersion")))
    {
        const int fv = obj.value(QStringLiteral("formatVersion")).toInt(0);
        if (fv <= 0)
        {
            if (errorOut)
                *errorOut = QStringLiteral("Invalid project formatVersion.");
            return false;
        }
        proj.formatVersion = fv;
    }

    proj.title = obj.value(QStringLiteral("title")).toString();
    proj.slug = obj.value(QStringLiteral("slug")).toString();
    proj.author = obj.value(QStringLiteral("author")).toString();
    proj.version = obj.value(QStringLiteral("version")).toString(QStringLiteral("1.0.0"));
    if (proj.version.isEmpty())
        proj.version = QStringLiteral("1.0.0");

    const QString fmtStr = obj.value(QStringLiteral("schemaFormat")).toString();
    const QString nameStr = obj.value(QStringLiteral("schemaName")).toString();
    proj.schemaFormat = schemaFromKey(!fmtStr.isEmpty() ? fmtStr : nameStr);
    if (proj.schemaFormat == GameFormat::Game::Unknown && !nameStr.isEmpty())
        proj.schemaFormat = schemaFromKey(nameStr);
    proj.schemaName = !nameStr.isEmpty() ? nameStr : GameFormat::gameName(proj.schemaFormat);

    proj.genre = normalizeGenre(obj.value(QStringLiteral("genre")).toString(QStringLiteral("rpg")));
    proj.workspaceDataDir = obj.value(QStringLiteral("workspaceDataDir")).toString();
    proj.pluginFileName = obj.value(QStringLiteral("pluginFileName")).toString();
    proj.startCell = obj.value(QStringLiteral("startCell")).toString();
    proj.exportOutputDir = obj.value(QStringLiteral("exportOutputDir")).toString();
    proj.customIconPath = obj.value(QStringLiteral("customIconPath")).toString();
    proj.customSplashPath = obj.value(QStringLiteral("customSplashPath")).toString();

    const QJsonValue modsVal = obj.value(QStringLiteral("modPlugins"));
    if (modsVal.isArray())
    {
        const QJsonArray arr = modsVal.toArray();
        for (const QJsonValue& item : arr)
        {
            const QString mod = item.toString().trimmed();
            if (!mod.isEmpty())
                proj.modPlugins.append(mod);
        }
    }

    *out = proj;
    return true;
}

bool GameProject::saveToFile(const QString& filePath, QString* errorOut) const
{
    if (filePath.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Project manifest path is empty.");
        return false;
    }

    const QFileInfo fi(filePath);
    if (!QDir().mkpath(fi.absolutePath()))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to create directory '%1'.").arg(fi.absolutePath());
        return false;
    }

    const QJsonDocument doc(toJsonObject());
    const QByteArray json = doc.toJson(QJsonDocument::Indented);

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open '%1' for writing: %2")
                            .arg(filePath, file.errorString());
        return false;
    }
    if (file.write(json) != json.size())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to write project manifest '%1': %2")
                            .arg(filePath, file.errorString());
        return false;
    }
    if (!file.commit())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to commit project manifest '%1': %2")
                            .arg(filePath, file.errorString());
        return false;
    }
    return true;
}

bool GameProject::loadFromFile(const QString& filePath,
                               GameProject* out,
                               QString* errorOut)
{
    if (filePath.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Project manifest path is empty.");
        return false;
    }

    QFile file(filePath);
    if (!file.exists())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Project manifest '%1' does not exist.").arg(filePath);
        return false;
    }
    if (!file.open(QIODevice::ReadOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to open '%1': %2")
                            .arg(filePath, file.errorString());
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError)
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to parse '%1': %2")
                            .arg(filePath, parseError.errorString());
        return false;
    }
    if (!doc.isObject())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Project manifest '%1' must be a JSON object.").arg(filePath);
        return false;
    }

    return fromJsonObject(doc.object(), out, errorOut);
}

// ---------------------------------------------------------------------------
// RecentProjectsStore
// ---------------------------------------------------------------------------

RecentProjectsStore::RecentProjectsStore(const QString& orgName,
                                         const QString& appName)
    : m_orgName(orgName.trimmed().isEmpty() ? QStringLiteral("OpenCK") : orgName.trimmed())
    , m_appName(appName.trimmed().isEmpty() ? QStringLiteral("OpenCK") : appName.trimmed())
{
}

QString RecentProjectsStore::normalizePathKey(const QString& path)
{
    if (path.trimmed().isEmpty())
        return QString();
    return QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed())).toLower();
}

QVector<RecentProjectsStore::Entry> RecentProjectsStore::list() const
{
    QSettings settings(m_orgName, m_appName);
    settings.beginGroup(kRecentGroupKey);
    const QByteArray raw = settings.value(kRecentEntriesKey).toByteArray();
    settings.endGroup();

    QVector<Entry> result;
    if (raw.isEmpty())
        return result;

    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (!doc.isArray())
        return result;

    QSet<QString> seen;
    const QJsonArray arr = doc.array();
    for (const QJsonValue& val : arr)
    {
        if (!val.isObject())
            continue;
        const QJsonObject obj = val.toObject();
        Entry entry;
        entry.title = obj.value(QStringLiteral("title")).toString();
        entry.projectJsonPath = obj.value(QStringLiteral("projectJsonPath")).toString();
        entry.schemaName = obj.value(QStringLiteral("schemaName")).toString();
        entry.genre = obj.value(QStringLiteral("genre")).toString();
        entry.lastOpenedIso = obj.value(QStringLiteral("lastOpenedIso")).toString();

        const QString key = normalizePathKey(entry.projectJsonPath);
        if (key.isEmpty() || seen.contains(key))
            continue;
        seen.insert(key);
        result.append(entry);
        if (result.size() >= kMaxEntries)
            break;
    }
    return result;
}

void RecentProjectsStore::writeEntries(const QVector<Entry>& entries)
{
    QJsonArray arr;
    const int count = qMin(entries.size(), kMaxEntries);
    for (int i = 0; i < count; ++i)
    {
        const Entry& e = entries.at(i);
        QJsonObject obj;
        obj.insert(QStringLiteral("title"), e.title);
        obj.insert(QStringLiteral("projectJsonPath"),
                   QDir::cleanPath(QDir::fromNativeSeparators(e.projectJsonPath.trimmed())));
        obj.insert(QStringLiteral("schemaName"), e.schemaName);
        obj.insert(QStringLiteral("genre"), e.genre);
        obj.insert(QStringLiteral("lastOpenedIso"), e.lastOpenedIso);
        arr.append(obj);
    }

    QSettings settings(m_orgName, m_appName);
    settings.beginGroup(kRecentGroupKey);
    settings.setValue(kRecentEntriesKey, QJsonDocument(arr).toJson(QJsonDocument::Compact));
    settings.endGroup();
    settings.sync();
}

void RecentProjectsStore::recordOpened(const Entry& entry)
{
    const QString key = normalizePathKey(entry.projectJsonPath);
    if (key.isEmpty())
        return;

    Entry normalized = entry;
    normalized.projectJsonPath =
        QDir::cleanPath(QDir::fromNativeSeparators(entry.projectJsonPath.trimmed()));
    if (normalized.lastOpenedIso.trimmed().isEmpty())
        normalized.lastOpenedIso = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    QVector<Entry> entries = list();
    for (int i = entries.size() - 1; i >= 0; --i)
    {
        if (normalizePathKey(entries.at(i).projectJsonPath) == key)
            entries.removeAt(i);
    }

    entries.prepend(normalized);
    if (entries.size() > kMaxEntries)
        entries.resize(kMaxEntries);

    writeEntries(entries);
}

void RecentProjectsStore::remove(const QString& projectJsonPath)
{
    const QString key = normalizePathKey(projectJsonPath);
    if (key.isEmpty())
        return;

    QVector<Entry> entries = list();
    bool changed = false;
    for (int i = entries.size() - 1; i >= 0; --i)
    {
        if (normalizePathKey(entries.at(i).projectJsonPath) == key)
        {
            entries.removeAt(i);
            changed = true;
        }
    }
    if (changed)
        writeEntries(entries);
}

void RecentProjectsStore::clear()
{
    QSettings settings(m_orgName, m_appName);
    settings.beginGroup(kRecentGroupKey);
    settings.remove(QString());
    settings.endGroup();
    settings.sync();
}

int RecentProjectsStore::pruneMissing()
{
    QVector<Entry> entries = list();
    int removed = 0;
    for (int i = entries.size() - 1; i >= 0; --i)
    {
        if (!QFileInfo::exists(entries.at(i).projectJsonPath))
        {
            entries.removeAt(i);
            ++removed;
        }
    }
    if (removed > 0)
        writeEntries(entries);
    return removed;
}

// ---------------------------------------------------------------------------
// GameProjectValidator
// ---------------------------------------------------------------------------

bool GameProjectValidator::ValidationReport::hasErrors() const
{
    for (const ValidationIssue& issue : issues)
    {
        if (issue.severity == ValidationIssue::Severity::Error)
            return true;
    }
    return false;
}

bool GameProjectValidator::ValidationReport::hasWarnings() const
{
    for (const ValidationIssue& issue : issues)
    {
        if (issue.severity == ValidationIssue::Severity::Warning)
            return true;
    }
    return false;
}

GameProjectValidator::ValidationReport GameProjectValidator::validate(
    const GameProject& project,
    const GameOwnershipGuard::InstallScannerFn& customScanner)
{
    ValidationReport report;

    auto addIssue = [&](ValidationIssue::Severity severity,
                        const QString& code,
                        const QString& message) {
        report.issues.append({ severity, code, message });
    };

    // 1. Validate Data/ directory
    const QString dataDir = project.workspaceDataDir.trimmed();
    if (dataDir.isEmpty())
    {
        addIssue(ValidationIssue::Severity::Error,
                 QStringLiteral("missing_data_dir"),
                 QStringLiteral("Project workspace Data/ directory is not configured."));
    }
    else if (!QDir(dataDir).exists())
    {
        addIssue(ValidationIssue::Severity::Error,
                 QStringLiteral("data_dir_not_found"),
                 QStringLiteral("Project workspace Data/ directory does not exist: %1").arg(dataDir));
    }

    // 2. Validate plugin file path
    const QString pluginName = project.pluginFileName.trimmed();
    QString resolvedPlugin;
    if (pluginName.isEmpty())
    {
        addIssue(ValidationIssue::Severity::Error,
                 QStringLiteral("missing_plugin_name"),
                 QStringLiteral("Project main plugin file name is empty."));
    }
    else
    {
        resolvedPlugin = project.resolvedPluginPath();
        if (resolvedPlugin.isEmpty() || !QFileInfo::exists(resolvedPlugin))
        {
            addIssue(ValidationIssue::Severity::Error,
                     QStringLiteral("missing_plugin_file"),
                     QStringLiteral("Main plugin file does not exist: %1").arg(resolvedPlugin));
        }
        else
        {
            // 3. Ownership guard check for existing plugin
            const GameOwnershipGuard::OwnershipCheckResult ownership = customScanner
                ? GameOwnershipGuard::verifyExecutionAllowed(resolvedPlugin, customScanner)
                : GameOwnershipGuard::verifyExecutionAllowed(resolvedPlugin);

            if (!ownership.allowed)
            {
                const QString detail = ownership.reason.isEmpty()
                    ? QStringLiteral("Ownership verification failed for '%1'.").arg(resolvedPlugin)
                    : ownership.reason;
                addIssue(ValidationIssue::Severity::Error,
                         QStringLiteral("ownership_blocked"),
                         detail);
            }
            else if (ownership.requirement == GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired)
            {
                addIssue(ValidationIssue::Severity::Info,
                         QStringLiteral("retail_base_verified"),
                         QStringLiteral("Verified licensed retail base for master '%1' (%2).")
                             .arg(ownership.matchedRetailMaster, ownership.verificationSource));
            }
            else
            {
                addIssue(ValidationIssue::Severity::Info,
                         QStringLiteral("standalone_verified"),
                         QStringLiteral("Original standalone plugin verified; ready for unrestricted export."));
            }
        }
    }

    // 4. Optional start cell warning
    if (project.startCell.trimmed().isEmpty())
    {
        addIssue(ValidationIssue::Severity::Warning,
                 QStringLiteral("missing_start_cell"),
                 QStringLiteral("No start cell is configured; players will spawn at the default cell."));
    }

    // 5. Custom icon / splash file warnings
    if (!project.customIconPath.trimmed().isEmpty()
        && !QFileInfo::exists(project.customIconPath.trimmed()))
    {
        addIssue(ValidationIssue::Severity::Warning,
                 QStringLiteral("missing_custom_icon"),
                 QStringLiteral("Custom icon file does not exist: %1").arg(project.customIconPath.trimmed()));
    }
    if (!project.customSplashPath.trimmed().isEmpty()
        && !QFileInfo::exists(project.customSplashPath.trimmed()))
    {
        addIssue(ValidationIssue::Severity::Warning,
                 QStringLiteral("missing_custom_splash"),
                 QStringLiteral("Custom splash image file does not exist: %1").arg(project.customSplashPath.trimmed()));
    }

    // 6. Mod plugin file warnings
    for (const QString& mod : project.modPlugins)
    {
        const QString trimmed = mod.trimmed();
        if (trimmed.isEmpty())
            continue;
        const QString modPath = resolveRelativeToDataDir(dataDir, trimmed);
        if (modPath.isEmpty() || !QFileInfo::exists(modPath))
        {
            addIssue(ValidationIssue::Severity::Warning,
                     QStringLiteral("missing_mod_plugin"),
                     QStringLiteral("Referenced mod plugin file does not exist: %1").arg(trimmed));
        }
    }

    const bool hasErrors = report.hasErrors();
    report.readyForPlay = !hasErrors;
    report.readyForExport = !hasErrors;
    return report;
}
