#ifndef OPENCK_TES3TO5MIGRATOR_HPP
#define OPENCK_TES3TO5MIGRATOR_HPP

// OpenCK v3.0 M31: reusable TES3 (Morrowind) -> TES5 (Skyrim SE) migration
// engine. Pure model layer (no Qt widgets, no engine dependency).

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>

struct Tes3To5Options
{
    bool master = false;            // also set FileFlag::Master on the output .esp
    QString author = QStringLiteral("OpenCK M31 Migrator");
    QString worldspaceEditorId;     // empty: derive from exterior cell ids
    QString worldspaceName;         // empty: worldspaceEditorId
    float waterHeight = 0.0f;       // fallback when the source has no WHGT
    // M33: optional creator loose Data directory scanned for referenced
    // NetImmerse 4.0.0.2 MODL meshes; retail game directories are refused.
    QString sourceDataDir;
    // M33: optional UI progress callback (model layer stays widget-free).
    std::function<void(const QString&)> progress;
};

struct MigrationReport
{
    bool ok = false;
    QString error;
    int objectsConverted = 0;
    int cellsConverted = 0;
    int exteriorCellsSplit = 0;
    int landCellsWritten = 0;
    int refsConverted = 0;
    int doorsLinked = 0;
    int npcsConverted = 0;
    int aiPackagesConverted = 0;
    int aiPackagesApproximated = 0;
    int questsConverted = 0;
    int dialogsConverted = 0;
    int infosConverted = 0;
    int conditionsConverted = 0;
    int conditionsUnmapped = 0;
    int scriptsConverted = 0;
    int scriptTodoLines = 0;
    int meshesConverted = 0;
    int meshesSkipped = 0;
    int approximated = 0;
    int skipped = 0;
    QMap<QString, quint32> idMap; // lowercase editorId/derived key -> target FormID
    QStringList warnings;
    QStringList todos;

    QJsonObject toJson() const;
    QByteArray toJsonBytes() const;
    bool writeJson(const QString& path, QString* error = nullptr) const;
};

// Migrates inputPath (creator TES3 plugin) to outputPath (TES5 plugin).
// Writes the JSON report to reportPath when non-empty. Inputs whose own file
// name or any master dependency is a reserved retail master are refused.
bool migrateTes3ToTes5(const QString& inputPath, const QString& outputPath,
                       const QString& reportPath = QString(),
                       const Tes3To5Options& options = Tes3To5Options(),
                       MigrationReport* report = nullptr);

#endif // OPENCK_TES3TO5MIGRATOR_HPP
