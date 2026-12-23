#ifndef GAMETEMPLATE_HPP
#define GAMETEMPLATE_HPP

#include "../../../libs/files/esm/gameformat.hpp"

#include <QString>
#include <QStringList>

class Data;

enum class GameTemplateKind
{
    BlankOriginal,
    FantasyRpgStarter,
    SciFiShooterStarter
};

struct GameTemplateConfig
{
    GameTemplateKind kind = GameTemplateKind::FantasyRpgStarter;
    GameFormat::Game schemaFormat = GameFormat::Game::Skyrim;
    QString gameTitle = QStringLiteral("Chronicles of the Sunforge");
    QString author = QStringLiteral("OpenCK Creator");
    QString esmFileName;   // Derived via slug + ".esm" if empty
    QString outputDataDir; // Target Data directory (e.g. .../Data)
    QString genre = QStringLiteral("rpg"); // "rpg", "shooter", "hybrid"
};

struct GameTemplateResult
{
    bool ok = false;
    QString pluginPath;
    QString startCellEditorId;
    QString exteriorStartCellEditorId; // center cell of the generated 3x3 exterior worldspace
    QString exteriorWorldEditorId;     // editor id of the generated 3x3 exterior worldspace
    QStringList generatedMeshes; // Relative paths e.g. "meshes/openck_starter/keep_floor.nif"
    QStringList warnings;
    QString error;
};

class GameTemplate
{
public:
    static QStringList supportedSchemaNames(); // "Morrowind (TES3)", "Oblivion", "Skyrim", "Fallout4", "Starfield"
    static GameFormat::Game schemaFromIndex(int index);

    static QStringList ensureStarterMeshes(const QString& dataDir,
                                           GameTemplateKind kind,
                                           QString* errorOut = nullptr);

    static GameTemplateResult populateData(Data& data,
                                           const GameTemplateConfig& config,
                                           QStringList* generatedMeshesOut = nullptr);

    static GameTemplateResult createInDirectory(const GameTemplateConfig& config);
};

#endif // GAMETEMPLATE_HPP
