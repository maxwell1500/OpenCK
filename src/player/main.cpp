#include "gameplayerwindow.hpp"

#include "../model/game/gameownershipguard.hpp"

#include <QApplication>
#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QStringList>

#include <cstdio>
#include <vector>

namespace
{

void reportFatalError(const QString& title, const QString& message)
{
    const QByteArray utf8 = message.toUtf8();
    std::fprintf(stderr, "%s: %s\n", title.toUtf8().constData(), utf8.constData());
    std::fflush(stderr);
    if (QGuiApplication::platformName() != QLatin1String("offscreen"))
        QMessageBox::critical(nullptr, title, message);
}

QString resolveGameJsonPluginPath(const QString& gameJsonPath,
                                  int& outWidth,
                                  int& outHeight,
                                  QString* errorOut)
{
    QFile f(gameJsonPath);
    if (!f.open(QIODevice::ReadOnly))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to open '%1'.").arg(gameJsonPath);
        return QString();
    }

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid game.json '%1': %2").arg(gameJsonPath, err.errorString());
        return QString();
    }

    const QJsonObject root = doc.object();
    const QDir baseDir = QFileInfo(gameJsonPath).absoluteDir();
    const QString pluginRel = root.value(QStringLiteral("plugin")).toString();
    const QString dataDirRel = root.value(QStringLiteral("dataDir")).toString(QStringLiteral("Data"));

    if (outWidth <= 0)
        outWidth = root.value(QStringLiteral("windowWidth")).toInt(1280);
    if (outHeight <= 0)
        outHeight = root.value(QStringLiteral("windowHeight")).toInt(720);

    if (pluginRel.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("game.json '%1' does not specify a 'plugin' field.").arg(gameJsonPath);
        return QString();
    }

    const QString resolvedDataDir = QFileInfo(dataDirRel).isAbsolute()
        ? QDir::cleanPath(dataDirRel)
        : QDir::cleanPath(baseDir.filePath(dataDirRel));

    if (QFileInfo(pluginRel).isAbsolute())
        return pluginRel;
    if (QFileInfo::exists(QDir(resolvedDataDir).filePath(pluginRel)))
        return QDir(resolvedDataDir).filePath(pluginRel);
    if (QFileInfo::exists(baseDir.filePath(pluginRel)))
        return baseDir.filePath(pluginRel);
    return QDir(resolvedDataDir).filePath(pluginRel);
}

QString findFirstPluginInDataDir(const QString& dataDirPath)
{
    const QDir dir(dataDirPath);
    if (!dir.exists())
        return QString();
    const QStringList filters = { QStringLiteral("*.esm"), QStringLiteral("*.esp"), QStringLiteral("*.esl") };
    const QFileInfoList entries = dir.entryInfoList(filters, QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
    if (!entries.isEmpty())
        return entries.first().absoluteFilePath();
    return QString();
}

} // namespace

int main(int argc, char* argv[])
{
    // Qt6 QApplication intercepts "--plugin <arg>" as its built-in "-plugin"
    // flag and strips it from argv before QCommandLineParser sees it.
    // Rewrite exact "--plugin" arguments (prior to "--") to "-p" in storage
    // that outlives QApplication, while keeping "--plugin" on optPlugin for --help.
    std::vector<QByteArray> argStorage;
    argStorage.reserve(argc > 0 ? static_cast<std::size_t>(argc) : 0);
    bool pastDoubleDash = false;
    for (int i = 0; i < argc; ++i)
    {
        QByteArray arg(argv[i] ? argv[i] : "");
        if (i > 0 && !pastDoubleDash)
        {
            if (arg == QByteArrayLiteral("--"))
                pastDoubleDash = true;
            else if (arg == QByteArrayLiteral("--plugin"))
                arg = QByteArrayLiteral("-p");
        }
        argStorage.push_back(std::move(arg));
    }

    std::vector<char*> rewrittenArgv;
    rewrittenArgv.reserve(argStorage.size() + 1);
    for (QByteArray& arg : argStorage)
        rewrittenArgv.push_back(arg.data());
    rewrittenArgv.push_back(nullptr);
    int rewrittenArgc = static_cast<int>(argStorage.size());

    QApplication app(rewrittenArgc, rewrittenArgv.data());
    app.setApplicationName(QStringLiteral("openck_player"));
    app.setOrganizationName(QStringLiteral("OpenCK"));
#ifdef OPENCK_VERSION
    app.setApplicationVersion(QStringLiteral(OPENCK_VERSION));
#else
    app.setApplicationVersion(QStringLiteral("2.0.0"));
#endif

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("OpenCK Standalone Game Player"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption optGame(QStringList{ QStringLiteral("g"), QStringLiteral("game") },
                                     QStringLiteral("Path to game.json manifest."),
                                     QStringLiteral("path"));
    const QCommandLineOption optPlugin(QStringList{ QStringLiteral("p"), QStringLiteral("plugin") },
                                       QStringLiteral("Path to .esm/.esp/.esl plugin."),
                                       QStringLiteral("path"));
    const QCommandLineOption optData(QStringList{ QStringLiteral("d"), QStringLiteral("data") },
                                     QStringLiteral("Path to Data directory."),
                                     QStringLiteral("dir"));
    const QCommandLineOption optCell(QStringList{ QStringLiteral("c"), QStringLiteral("cell") },
                                     QStringLiteral("Starting cell editor ID."),
                                     QStringLiteral("cellId"));
    const QCommandLineOption optWidth(QStringLiteral("width"),
                                      QStringLiteral("Window width in pixels."),
                                      QStringLiteral("px"));
    const QCommandLineOption optHeight(QStringLiteral("height"),
                                       QStringLiteral("Window height in pixels."),
                                       QStringLiteral("px"));
    const QCommandLineOption optFullscreen(QStringLiteral("fullscreen"),
                                           QStringLiteral("Launch in fullscreen mode."));

    parser.addOption(optGame);
    parser.addOption(optPlugin);
    parser.addOption(optData);
    parser.addOption(optCell);
    parser.addOption(optWidth);
    parser.addOption(optHeight);
    parser.addOption(optFullscreen);
    parser.addPositionalArgument(QStringLiteral("target"),
                                 QStringLiteral("Optional path to game.json or .esm/.esp/.esl plugin."),
                                 QStringLiteral("[target]"));
    parser.process(app);

    QString gameJsonPath = parser.value(optGame).trimmed();
    QString pluginPath = parser.value(optPlugin).trimmed();
    QString dataDir = parser.value(optData).trimmed();
    const QString startCell = parser.value(optCell).trimmed();

    int width = parser.isSet(optWidth) ? parser.value(optWidth).toInt() : 0;
    int height = parser.isSet(optHeight) ? parser.value(optHeight).toInt() : 0;
    const bool fullscreen = parser.isSet(optFullscreen);

    const QStringList positional = parser.positionalArguments();
    if (!positional.isEmpty() && gameJsonPath.isEmpty() && pluginPath.isEmpty())
    {
        const QString posArg = positional.first().trimmed();
        if (posArg.endsWith(QLatin1String(".json"), Qt::CaseInsensitive))
            gameJsonPath = posArg;
        else
            pluginPath = posArg;
    }

    // Auto-discover <appDir>/game.json or <appDir>/Data/*.esm when no target is supplied
    if (gameJsonPath.isEmpty() && pluginPath.isEmpty())
    {
        const QDir appDir(QCoreApplication::applicationDirPath());
        const QString appGameJson = appDir.filePath(QStringLiteral("game.json"));
        if (QFileInfo::exists(appGameJson))
        {
            gameJsonPath = appGameJson;
        }
        else
        {
            const QString appDataPlugin = findFirstPluginInDataDir(appDir.filePath(QStringLiteral("Data")));
            if (!appDataPlugin.isEmpty())
            {
                pluginPath = appDataPlugin;
                if (dataDir.isEmpty())
                    dataDir = appDir.filePath(QStringLiteral("Data"));
            }
            else
            {
                const QDir cwd = QDir::current();
                if (QFileInfo::exists(cwd.filePath(QStringLiteral("game.json"))))
                {
                    gameJsonPath = cwd.filePath(QStringLiteral("game.json"));
                }
                else
                {
                    const QString cwdDataPlugin = findFirstPluginInDataDir(cwd.filePath(QStringLiteral("Data")));
                    if (!cwdDataPlugin.isEmpty())
                    {
                        pluginPath = cwdDataPlugin;
                        if (dataDir.isEmpty())
                            dataDir = cwd.filePath(QStringLiteral("Data"));
                    }
                }
            }
        }
    }

    if (gameJsonPath.isEmpty() && pluginPath.isEmpty())
    {
        reportFatalError(QStringLiteral("OpenCK Player"),
                         QStringLiteral("No game.json or plugin specified, and none found in application Data directory."));
        return 1;
    }

    // 1. Strict ownership verification BEFORE loading any plugin data
    QString preflightPlugin = pluginPath;
    if (!gameJsonPath.isEmpty())
    {
        QString manifestErr;
        preflightPlugin = resolveGameJsonPluginPath(gameJsonPath, width, height, &manifestErr);
        if (preflightPlugin.isEmpty())
        {
            reportFatalError(QStringLiteral("OpenCK Player"), manifestErr);
            return 2;
        }
    }

    const GameOwnershipGuard::OwnershipCheckResult ownership =
        GameOwnershipGuard::verifyExecutionAllowed(preflightPlugin);
    if (!ownership.allowed)
    {
        reportFatalError(QStringLiteral("Ownership Verification Failed"), ownership.reason);
        return 2;
    }

    if (width <= 0) width = 1280;
    if (height <= 0) height = 720;

    GamePlayerWindow window;
    window.resize(width, height);

    QString loadErr;
    bool loaded = false;
    if (!gameJsonPath.isEmpty())
    {
        loaded = window.startFromGameJson(gameJsonPath, &loadErr);
    }
    else
    {
        const QString resolvedData = dataDir.isEmpty()
            ? QFileInfo(pluginPath).absolutePath()
            : dataDir;
        QString retailFallback;
        if (ownership.requirement == GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired)
            retailFallback = ownership.matchedInstallPath;
        loaded = window.startFromPlugin(pluginPath, resolvedData, startCell, retailFallback, &loadErr);
    }

    if (!loaded)
    {
        reportFatalError(QStringLiteral("OpenCK Player Load Error"),
                         loadErr.isEmpty() ? QStringLiteral("Failed to load game.") : loadErr);
        return 2;
    }

    if (fullscreen)
        window.showFullScreen();
    else
        window.show();

    return app.exec();
}
