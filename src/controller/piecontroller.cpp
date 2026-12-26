#include "controller/piecontroller.hpp"

#include "../model/doc/document.hpp"
#include "../model/world/data.hpp"
#include "filepaths.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace
{

#ifdef Q_OS_WIN
bool postGracefulWindowClose(qint64 pid)
{
    if (pid <= 0)
        return false;
    struct CloseCtx
    {
        DWORD targetPid = 0;
        int posted = 0;
    } ctx;
    ctx.targetPid = static_cast<DWORD>(pid);
    ::EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<CloseCtx*>(lParam);
            DWORD winPid = 0;
            ::GetWindowThreadProcessId(hwnd, &winPid);
            if (winPid == c->targetPid)
            {
                ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
                ++c->posted;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.posted > 0;
}
#endif

QString formatNumber(float value)
{
    if (std::fabs(value) < 1.0e-7f)
        value = 0.0f;
    return QString::number(static_cast<double>(value), 'g', 7);
}

QString resolveMasterFile(const QString& candidate, const QString& dataDir)
{
    const QFileInfo candidateInfo(candidate);
    QStringList probes;
    if (candidateInfo.isAbsolute())
        probes << candidate;
    else
    {
        if (!dataDir.isEmpty())
        {
            probes << QDir(dataDir).filePath(candidate);
            probes << QDir(dataDir).filePath(candidateInfo.fileName());
        }
        probes << candidate;
    }
    for (const QString& probe : probes)
    {
        const QFileInfo info(probe);
        if (info.exists() && info.isFile())
            return QDir::cleanPath(info.absoluteFilePath());
    }
    if (dataDir.isEmpty())
        return QString();
    const QString target = candidateInfo.fileName().toLower();
    if (target.isEmpty())
        return QString();
    const QFileInfoList entries = QDir(dataDir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& entry : entries)
    {
        if (entry.fileName().compare(target, Qt::CaseInsensitive) == 0)
            return QDir::cleanPath(entry.absoluteFilePath());
    }
    return QString();
}

QStringList collectLoadedMasterPaths(Data* data, const QString& activePluginPath, const QString& dataDir)
{
    QStringList result;
    if (!data)
        return result;
    const QString activeName = QFileInfo(activePluginPath).fileName().toLower();
    QStringList candidates;
    for (const MasterData& master : data->getMasters())
    {
        if (!master.name.trimmed().isEmpty())
            candidates << master.name.trimmed();
    }
    for (const QString& contentFile : data->getContentFiles())
    {
        if (!contentFile.trimmed().isEmpty())
            candidates << contentFile.trimmed();
    }
    QSet<QString> seen;
    for (const QString& candidate : candidates)
    {
        const QString baseName = QFileInfo(candidate).fileName();
        if (baseName.isEmpty())
            continue;
        const QString lowerBase = baseName.toLower();
        if (!activeName.isEmpty() && lowerBase == activeName)
            continue;
        const QString resolved = resolveMasterFile(candidate, dataDir);
        if (resolved.isEmpty())
            continue;
        const QString key = resolved.toLower();
        if (!seen.contains(key))
        {
            seen.insert(key);
            result << resolved;
        }
    }
    return result;
}

} // namespace

PieController::PieController(QObject* parent)
    : QObject(parent)
{
    qRegisterMetaType<PieExitPose>("PieExitPose");
}

PieController::~PieController()
{
    if (mProcess)
    {
        QProcess* proc = mProcess;
        mProcess = nullptr;
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning)
        {
#ifdef Q_OS_WIN
            postGracefulWindowClose(proc->processId());
#endif
            proc->terminate();
            if (!proc->waitForFinished(800))
            {
                proc->kill();
                proc->waitForFinished(1200);
            }
        }
        delete proc;
    }
    cleanupTemp();
}

QString PieController::locateEngineBinary(const QString& appDirOverride)
{
    const QString envOverride = qEnvironmentVariable("OPENCK_ENGINE_PATH").trimmed();
    if (!envOverride.isEmpty() && QFileInfo(envOverride).isFile())
        return QDir::cleanPath(QFileInfo(envOverride).absoluteFilePath());

    const QString appDir = appDirOverride.trimmed().isEmpty()
        ? QCoreApplication::applicationDirPath()
        : QDir(appDirOverride).absolutePath();
    const QString exeName =
#ifdef Q_OS_WIN
        QStringLiteral("openck_engine.exe");
#else
        QStringLiteral("openck_engine");
#endif
    QStringList candidates = {
        QDir(appDir).filePath(exeName),
        QDir(appDir).filePath(QStringLiteral("../") + exeName),
        QDir(appDir).filePath(QStringLiteral("../../") + exeName),
        QDir(appDir).filePath(QStringLiteral("../../bin/RelWithDebInfo/") + exeName),
        QDir(appDir).filePath(QStringLiteral("../../bin/Release/") + exeName),
        QDir(appDir).filePath(QStringLiteral("../../bin/Debug/") + exeName),
        QDir::current().filePath(exeName),
        QDir::current().filePath(QStringLiteral("build/bin/RelWithDebInfo/") + exeName),
        QDir::current().filePath(QStringLiteral("build/bin/Release/") + exeName),
        QDir::current().filePath(QStringLiteral("build/bin/Debug/") + exeName),
    };
    // Walk up from the executable directory as a fallback for installed or
    // out-of-tree build layouts.
    QDir cursor(appDir);
    for (int depth = 0; depth < 4; ++depth)
    {
        if (!cursor.cdUp())
            break;
        candidates << cursor.filePath(QStringLiteral("build/bin/RelWithDebInfo/") + exeName)
                   << cursor.filePath(QStringLiteral("build/bin/Release/") + exeName)
                   << cursor.filePath(QStringLiteral("build/bin/Debug/") + exeName)
                   << cursor.filePath(QStringLiteral("bin/RelWithDebInfo/") + exeName)
                   << cursor.filePath(QStringLiteral("bin/Release/") + exeName);
    }
    for (const QString& candidate : candidates)
    {
        const QFileInfo info(QDir::cleanPath(candidate));
        if (info.exists() && info.isFile())
            return info.absoluteFilePath();
    }
    return QString();
}

QVector3D PieController::editorGameUnitsToEngineMeters(const QVector3D& editorGameUnits)
{
    constexpr float kToMeters = 0.01f;
    return QVector3D(editorGameUnits.x() * kToMeters,
                     editorGameUnits.z() * kToMeters,
                     -editorGameUnits.y() * kToMeters);
}

QVector3D PieController::engineMetersToEditorGameUnits(const QVector3D& engineMeters)
{
    constexpr float kToGameUnits = 100.0f;
    return QVector3D(engineMeters.x() * kToGameUnits,
                     -engineMeters.z() * kToGameUnits,
                     engineMeters.y() * kToGameUnits);
}

QStringList PieController::buildArguments(const PieLaunchRequest& request)
{
    QStringList args;
    args << (request.headlessLoad ? QStringLiteral("--headless-load") : QStringLiteral("--game"))
         << request.gamePath;
    if (!request.cellEditorId.trimmed().isEmpty())
        args << QStringLiteral("--cell") << request.cellEditorId.trimmed();
    if (request.playInEditor)
        args << QStringLiteral("--play-in-editor");
    if (request.hasSpawn)
    {
        const QVector3D engine = editorGameUnitsToEngineMeters(request.editorPosition);
        args << QStringLiteral("--spawn")
             << QStringLiteral("%1,%2,%3").arg(formatNumber(engine.x()), formatNumber(engine.y()),
                                               formatNumber(engine.z()));
    }
    if (request.includeAim)
    {
        args << QStringLiteral("--yaw") << formatNumber(request.yawRadians)
             << QStringLiteral("--pitch") << formatNumber(request.pitchRadians);
    }
    if (!request.dataDir.trimmed().isEmpty())
        args << QStringLiteral("--data-dir") << QDir::cleanPath(request.dataDir.trimmed());
    for (const QString& masterPath : request.masterPaths)
    {
        if (!masterPath.trimmed().isEmpty())
            args << QStringLiteral("--master") << QDir::cleanPath(masterPath.trimmed());
    }
    if (!request.exitPoseFile.trimmed().isEmpty())
        args << QStringLiteral("--exit-pose-file") << QDir::cleanPath(request.exitPoseFile.trimmed());
    const int lodRadius = std::clamp(request.lodRadius, 0, 8);
    const float viewDistance = std::isfinite(request.viewDistanceMeters)
        ? std::clamp(request.viewDistanceMeters, 100.0f, 600.0f)
        : 200.0f;
    args << QStringLiteral("--lod-radius") << QString::number(lodRadius)
         << QStringLiteral("--view-distance") << formatNumber(viewDistance);
    args << request.extraArguments;
    return args;
}

bool PieController::parseExitPoseJson(const QByteArray& json, PieExitPose* out, QString* error)
{
    if (out)
        *out = PieExitPose{};
    auto fail = [&](const QString& message) {
        if (error)
            *error = message;
        return false;
    };
    if (error)
        error->clear();
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(QStringLiteral("invalid exit pose JSON: %1")
                        .arg(parseError.error != QJsonParseError::NoError
                                 ? parseError.errorString()
                                 : QStringLiteral("top-level value is not an object")));
    const QJsonObject obj = doc.object();

    const QJsonValue cellValue = obj.value(QStringLiteral("cell"));
    if (!cellValue.isString())
        return fail(QStringLiteral("exit pose is missing string field 'cell'"));
    const QJsonValue gridXValue = obj.value(QStringLiteral("gridX"));
    const QJsonValue gridYValue = obj.value(QStringLiteral("gridY"));
    if (!gridXValue.isDouble() || !gridYValue.isDouble())
        return fail(QStringLiteral("exit pose is missing numeric grid fields"));
    const double gridXDouble = gridXValue.toDouble();
    const double gridYDouble = gridYValue.toDouble();
    if (!std::isfinite(gridXDouble) || !std::isfinite(gridYDouble) ||
        std::fabs(gridXDouble - std::round(gridXDouble)) > 1.0e-6 ||
        std::fabs(gridYDouble - std::round(gridYDouble)) > 1.0e-6)
        return fail(QStringLiteral("exit pose grid fields are not integers"));

    struct NumberField
    {
        const char* name;
        float* target;
    };
    float x = 0.0f, y = 0.0f, z = 0.0f, yaw = 0.0f, pitch = 0.0f;
    const NumberField fields[] = {
        {"x", &x}, {"y", &y}, {"z", &z}, {"yaw", &yaw}, {"pitch", &pitch},
    };
    for (const NumberField& field : fields)
    {
        const QJsonValue value = obj.value(QLatin1String(field.name));
        if (!value.isDouble())
            return fail(QStringLiteral("exit pose is missing numeric field '%1'")
                            .arg(QLatin1String(field.name)));
        const double number = value.toDouble();
        if (!std::isfinite(number))
            return fail(QStringLiteral("exit pose field '%1' is not finite")
                            .arg(QLatin1String(field.name)));
        *field.target = static_cast<float>(number);
    }

    if (out)
    {
        out->cell = cellValue.toString();
        out->gridX = static_cast<int>(std::lround(gridXDouble));
        out->gridY = static_cast<int>(std::lround(gridYDouble));
        out->x = x;
        out->y = y;
        out->z = z;
        out->yaw = yaw;
        out->pitch = pitch;
    }
    return true;
}

bool PieController::readExitPoseFile(const QString& path, PieExitPose* out, QString* error)
{
    if (out)
        *out = PieExitPose{};
    if (error)
        error->clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        if (error)
            *error = QStringLiteral("cannot read exit pose file '%1': %2").arg(path, file.errorString());
        return false;
    }
    return parseExitPoseJson(file.readAll(), out, error);
}

bool PieController::saveDocumentSnapshot(Document* document, const QString& destination, QString* error)
{
    if (error)
        error->clear();
    if (!document)
    {
        if (error)
            *error = QStringLiteral("no active document to stage");
        return false;
    }
    if (destination.trimmed().isEmpty())
    {
        if (error)
            *error = QStringLiteral("empty PIE snapshot path");
        return false;
    }
    if (!document->saveSnapshot(destination))
    {
        if (error)
            *error = QStringLiteral("failed to stage plugin snapshot '%1'").arg(destination);
        return false;
    }
    if (!QFileInfo::exists(destination))
    {
        if (error)
            *error = QStringLiteral("staged plugin snapshot was not written: '%1'").arg(destination);
        return false;
    }
    return true;
}

bool PieController::ensureTempDir(QString* error)
{
    if (mTempDir && mTempDir->isValid())
        return true;
    const QString templ = QDir(QDir::tempPath()).filePath(QStringLiteral("OpenCK_PIE_XXXXXX"));
    mTempDir = std::make_unique<QTemporaryDir>(templ);
    if (!mTempDir->isValid())
    {
        mTempDir.reset();
        if (error)
            *error = QStringLiteral("could not create a temporary PIE staging directory under '%1'")
                         .arg(QDir::tempPath());
        return false;
    }
    return true;
}

void PieController::cleanupTemp()
{
    if (mTempDir)
    {
        mTempDir->remove();
        mTempDir.reset();
    }
}

bool PieController::start(const PieLaunchRequest& request, QString* error)
{
    if (error)
        error->clear();
    auto fail = [&](const QString& message) {
        mLastError = message;
        if (error)
            *error = message;
        return false;
    };
    if (mProcess && mProcess->state() != QProcess::NotRunning)
        return fail(QStringLiteral("Play-in-Editor is already running"));
    if (request.gamePath.trimmed().isEmpty())
        return fail(QStringLiteral("no game manifest or plugin was provided for Play-in-Editor"));

    mEnginePath = locateEngineBinary();
    if (mEnginePath.isEmpty())
        return fail(QStringLiteral("openck_engine binary not found beside openck or in the build output"));

    PieLaunchRequest resolved = request;
    if (resolved.exitPoseFile.trimmed().isEmpty())
    {
        QString tempError;
        if (!ensureTempDir(&tempError))
        {
            cleanupTemp();
            return fail(tempError);
        }
        resolved.exitPoseFile = QDir(mTempDir->path()).filePath(QStringLiteral("exit_pose.json"));
    }
    mExitPoseFile = QDir::cleanPath(resolved.exitPoseFile);
    mCapturedOutput.clear();
    mStdoutBuffer.clear();
    mStderrBuffer.clear();
    mLastExitPose = PieExitPose{};
    mStopRequested = false;

    QProcess* proc = new QProcess(this);
    proc->setProgram(mEnginePath);
    proc->setArguments(buildArguments(resolved));
    proc->setProcessChannelMode(QProcess::SeparateChannels);
    connect(proc, &QProcess::readyReadStandardOutput, this, [this]() {
        if (mProcess && mProcess->state() != QProcess::NotRunning)
            drainStreams(false);
    });
    connect(proc, &QProcess::readyReadStandardError, this, [this]() {
        if (mProcess && mProcess->state() != QProcess::NotRunning)
            drainStreams(false);
    });
    connect(proc, &QProcess::started, this, [this]() { emit started(); });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &PieController::handleFinished);
    connect(proc, &QProcess::errorOccurred, this, &PieController::handleProcessError);
    mProcess = proc;
    proc->start();
    if (!proc->waitForStarted(3000))
    {
        const QString startError = proc->errorString().isEmpty()
            ? QStringLiteral("failed to start openck_engine")
            : proc->errorString();
        if (mProcess == proc)
        {
            mProcess = nullptr;
            proc->disconnect(this);
            proc->deleteLater();
            cleanupTemp();
        }
        return fail(startError);
    }
    return true;
}

bool PieController::startFromDocument(const QString& gameManifestPath,
                                      Document* document,
                                      Data* data,
                                      const QString& currentPluginPath,
                                      const QString& dataDir,
                                      const QString& cellEditorId,
                                      const QVector3D& editorPosition,
                                      float yawRadians,
                                      float pitchRadians,
                                      bool headlessLoad,
                                      QString* error)
{
    if (error)
        error->clear();
    if (mProcess && mProcess->state() != QProcess::NotRunning)
    {
        if (error)
            *error = QStringLiteral("Play-in-Editor is already running");
        return false;
    }
    cleanupTemp();
    mStagedPluginPath.clear();
    QString tempError;
    if (!ensureTempDir(&tempError))
    {
        if (error)
            *error = tempError;
        return false;
    }

    PieLaunchRequest request;
    request.dataDir = dataDir;
    request.cellEditorId = cellEditorId;
    request.headlessLoad = headlessLoad;
    request.playInEditor = true;
    request.hasSpawn = true;
    request.editorPosition = editorPosition;
    request.includeAim = true;
    request.yawRadians = yawRadians;
    request.pitchRadians = pitchRadians;
    {
        QSettings conf(FilePaths::configFilePath(), QSettings::IniFormat);
        conf.beginGroup(QStringLiteral("Display"));
        const int renderDistance = conf.value(QStringLiteral("RenderDistance"), 200).toInt();
        const int lodRadius = conf.value(QStringLiteral("LodRadius"), 3).toInt();
        conf.endGroup();
        request.viewDistanceMeters = static_cast<float>(std::clamp(renderDistance, 100, 600));
        request.lodRadius = std::clamp(lodRadius, 0, 8);
    }

    if (!gameManifestPath.trimmed().isEmpty())
    {
        request.gamePath = QDir::cleanPath(QFileInfo(gameManifestPath).absoluteFilePath());
    }
    else
    {
        if (!document)
        {
            if (error)
                *error = QStringLiteral("no active plugin document to stage");
            cleanupTemp();
            return false;
        }
        const bool esm = QFileInfo(currentPluginPath).suffix().compare(QStringLiteral("esm"), Qt::CaseInsensitive) == 0;
        const QString extension = esm ? QStringLiteral(".esm") : QStringLiteral(".esp");
        const QString snapshotPath = QDir(mTempDir->path()).filePath(QStringLiteral("pie_staged_plugin") + extension);
        QString snapshotError;
        if (!saveDocumentSnapshot(document, snapshotPath, &snapshotError))
        {
            if (error)
                *error = snapshotError;
            cleanupTemp();
            return false;
        }
        request.gamePath = snapshotPath;
        request.masterPaths = collectLoadedMasterPaths(data, currentPluginPath, dataDir);
        mStagedPluginPath = snapshotPath;
    }

    if (!start(request, error))
    {
        mStagedPluginPath.clear();
        cleanupTemp();
        return false;
    }
    return true;
}

void PieController::stop(int graceMs)
{
    if (!mProcess)
    {
        cleanupTemp();
        return;
    }
    QProcess* proc = mProcess;
    if (proc->state() == QProcess::NotRunning)
        return;
    mStopRequested = true;
#ifdef Q_OS_WIN
    postGracefulWindowClose(proc->processId());
#endif
    proc->terminate();
    QPointer<QProcess> guard(proc);
    QTimer::singleShot(qMax(0, graceMs), this, [this, guard]() {
        if (!guard)
            return;
        QProcess* process = guard.data();
        if (mProcess == process && process->state() != QProcess::NotRunning)
            process->kill();
    });
}

bool PieController::isRunning() const
{
    return mProcess && mProcess->state() != QProcess::NotRunning;
}

void PieController::drainStreams(bool flushTrailing)
{
    if (!mProcess)
        return;
    auto emitBuffered = [this](QByteArray& buffer, bool flush) {
        for (;;)
        {
            const int newline = buffer.indexOf('\n');
            if (newline < 0)
                break;
            QByteArray line = buffer.left(newline);
            buffer.remove(0, newline + 1);
            if (line.endsWith('\r'))
                line.chop(1);
            const QString text = QString::fromUtf8(line);
            mCapturedOutput += text;
            mCapturedOutput += QLatin1Char('\n');
            emit outputLine(text);
        }
        if (flush && !buffer.isEmpty())
        {
            QByteArray line = buffer;
            buffer.clear();
            if (line.endsWith('\r'))
                line.chop(1);
            const QString text = QString::fromUtf8(line);
            mCapturedOutput += text;
            mCapturedOutput += QLatin1Char('\n');
            emit outputLine(text);
        }
    };
    mStdoutBuffer += mProcess->readAllStandardOutput();
    mStderrBuffer += mProcess->readAllStandardError();
    emitBuffered(mStdoutBuffer, flushTrailing);
    emitBuffered(mStderrBuffer, flushTrailing);
}

void PieController::handleFinished(int exitCode, QProcess::ExitStatus status)
{
    QProcess* proc = qobject_cast<QProcess*>(sender());
    if (!proc || proc != mProcess)
        return;
    drainStreams(true);
    const QString posePath = mExitPoseFile;
    const bool cleanExit = exitCode == 0 && status == QProcess::NormalExit;
    PieExitPose pose;
    bool havePose = false;
    if (cleanExit && !posePath.isEmpty())
    {
        QString poseError;
        if (readExitPoseFile(posePath, &pose, &poseError))
            havePose = true;
        else
            emit errorOccurred(poseError);
    }
    else if (!cleanExit)
    {
        mStopRequested = false;
        emit errorOccurred(status == QProcess::CrashExit
                               ? QStringLiteral("Play-in-Editor engine crashed")
                               : QStringLiteral("Play-in-Editor engine exited with code %1").arg(exitCode));
    }
    cleanupTemp();
    mProcess = nullptr;
    proc->deleteLater();
    if (havePose)
    {
        mLastExitPose = pose;
        emit exitPoseReady(pose);
    }
    emit finished(exitCode, status);
}

void PieController::handleProcessError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart)
    {
        QProcess* proc = qobject_cast<QProcess*>(sender());
        const QString message = proc && !proc->errorString().isEmpty()
            ? proc->errorString()
            : QStringLiteral("failed to start openck_engine");
        if (proc && proc == mProcess)
        {
            mProcess = nullptr;
            proc->disconnect(this);
            proc->deleteLater();
        }
        cleanupTemp();
        mLastError = message;
        emit errorOccurred(message);
    }
    else if (error == QProcess::Crashed)
    {
        emit errorOccurred(QStringLiteral("Play-in-Editor engine crashed"));
    }
}
