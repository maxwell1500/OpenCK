#ifndef GAMEPROJECT_HPP
#define GAMEPROJECT_HPP

#include "../../../libs/files/esm/gameformat.hpp"
#include "gameownershipguard.hpp"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

struct GameProject
{
    int formatVersion = 1;
    QString title;
    QString slug;
    QString author;
    QString version = QStringLiteral("1.0.0");
    GameFormat::Game schemaFormat = GameFormat::Game::Skyrim;
    QString schemaName;
    QString genre = QStringLiteral("rpg"); // "rpg", "shooter", "hybrid"
    QString workspaceDataDir;
    QString pluginFileName;
    QString startCell;
    QString exportOutputDir;
    QString customIconPath;
    QString customSplashPath;
    QStringList modPlugins;

    static QString defaultManifestPath(const QString& projectDir);
    static QString scriptRuntimeNotice(GameFormat::Game format);

    QString resolvedPluginPath() const;

    QJsonObject toJsonObject() const;
    static bool fromJsonObject(const QJsonObject& obj,
                               GameProject* out,
                               QString* errorOut = nullptr);

    bool saveToFile(const QString& filePath, QString* errorOut = nullptr) const;
    static bool loadFromFile(const QString& filePath,
                             GameProject* out,
                             QString* errorOut = nullptr);
};

class RecentProjectsStore
{
public:
    static constexpr int kMaxEntries = 12;

    struct Entry
    {
        QString title;
        QString projectJsonPath;
        QString schemaName;
        QString genre;
        QString lastOpenedIso;
    };

    explicit RecentProjectsStore(const QString& orgName = QStringLiteral("OpenCK"),
                                 const QString& appName = QStringLiteral("OpenCK"));

    QVector<Entry> list() const;
    void recordOpened(const Entry& entry);
    void remove(const QString& projectJsonPath);
    void clear();
    int pruneMissing();

private:
    static QString normalizePathKey(const QString& path);
    void writeEntries(const QVector<Entry>& entries);

    QString m_orgName;
    QString m_appName;
};

class GameProjectValidator
{
public:
    struct ValidationIssue
    {
        enum class Severity
        {
            Info,
            Warning,
            Error
        };

        Severity severity = Severity::Info;
        QString code;
        QString message;
    };

    struct ValidationReport
    {
        bool readyForPlay = false;
        bool readyForExport = false;
        QVector<ValidationIssue> issues;

        bool hasErrors() const;
        bool hasWarnings() const;
    };

    static ValidationReport validate(
        const GameProject& project,
        const GameOwnershipGuard::InstallScannerFn& customScanner = {});
};

#endif // GAMEPROJECT_HPP
