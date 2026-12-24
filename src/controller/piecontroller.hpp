#ifndef OPENCK_PIECONTROLLER_HPP
#define OPENCK_PIECONTROLLER_HPP

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector3D>

#include <memory>

class Data;
class Document;
class QTemporaryDir;

struct PieExitPose
{
    QString cell;
    int gridX = 0;
    int gridY = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
};

struct PieLaunchRequest
{
    QString gamePath;                 // game.json or staged plugin path (--game / --headless-load)
    QString dataDir;                  // --data-dir
    QString cellEditorId;             // --cell
    bool headlessLoad = false;        // use --headless-load instead of --game
    bool playInEditor = true;         // --play-in-editor
    bool hasSpawn = true;             // emit --spawn from editorPosition
    QVector3D editorPosition;         // editor Z-up game units (cm)
    bool includeAim = true;           // emit --yaw and --pitch
    float yawRadians = 0.0f;
    float pitchRadians = 0.0f;
    QStringList masterPaths;          // repeated --master
    QString exitPoseFile;             // --exit-pose-file
    int lodRadius = 3;                // --lod-radius (0..8)
    float viewDistanceMeters = 200.0f; // --view-distance (100..600 m)
    QStringList extraArguments;
};

class PieController : public QObject
{
    Q_OBJECT

public:
    explicit PieController(QObject* parent = nullptr);
    ~PieController() override;

    static QString locateEngineBinary(const QString& appDir = QString());
    static QVector3D editorGameUnitsToEngineMeters(const QVector3D& editorGameUnits);
    static QVector3D engineMetersToEditorGameUnits(const QVector3D& engineMeters);
    static QStringList buildArguments(const PieLaunchRequest& request);
    static bool parseExitPoseJson(const QByteArray& json, PieExitPose* out, QString* error = nullptr);
    static bool readExitPoseFile(const QString& path, PieExitPose* out, QString* error = nullptr);
    static bool saveDocumentSnapshot(Document* document, const QString& destination, QString* error = nullptr);

    bool start(const PieLaunchRequest& request, QString* error = nullptr);
    bool startFromDocument(const QString& gameManifestPath,
                           Document* document,
                           Data* data,
                           const QString& currentPluginPath,
                           const QString& dataDir,
                           const QString& cellEditorId,
                           const QVector3D& editorPosition,
                           float yawRadians,
                           float pitchRadians,
                           bool headlessLoad,
                           QString* error = nullptr);
    void stop(int graceMs = 1500);

    bool isRunning() const;
    QProcess* process() const { return mProcess; }
    QString enginePath() const { return mEnginePath; }
    QString exitPoseFile() const { return mExitPoseFile; }
    QString stagedPluginPath() const { return mStagedPluginPath; }
    QString capturedOutput() const { return mCapturedOutput; }
    QString lastError() const { return mLastError; }
    const PieExitPose& lastExitPose() const { return mLastExitPose; }

signals:
    void started();
    void outputLine(const QString& line);
    void finished(int exitCode, QProcess::ExitStatus exitStatus);
    void exitPoseReady(const PieExitPose& pose);
    void errorOccurred(const QString& message);

private:
    bool ensureTempDir(QString* error);
    void cleanupTemp();
    void drainStreams(bool flushTrailing);
    void handleFinished(int exitCode, QProcess::ExitStatus status);
    void handleProcessError(QProcess::ProcessError error);

    QProcess* mProcess = nullptr;
    std::unique_ptr<QTemporaryDir> mTempDir;
    QString mEnginePath;
    QString mExitPoseFile;
    QString mStagedPluginPath;
    QString mCapturedOutput;
    QString mLastError;
    QByteArray mStdoutBuffer;
    QByteArray mStderrBuffer;
    PieExitPose mLastExitPose;
    bool mStopRequested = false;
};

Q_DECLARE_METATYPE(PieExitPose)

#endif // OPENCK_PIECONTROLLER_HPP
