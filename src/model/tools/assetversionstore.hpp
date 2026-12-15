#ifndef ASSETVERSIONSTORE_HPP
#define ASSETVERSIONSTORE_HPP

#include <QDateTime>
#include <QString>
#include <QVector>

// Per-asset local snapshot vault for NIF meshes and paired Blender (.blend)
// scenes edited via Blender Live-Sync or OpenCK's mesh tools.
//
// History is stored zero-config inside `.openck_history/<asset-key>/`:
//   - manifest.json lists revisions ordered chronologically.
//   - Immutable `<rev>_<tag>.nif` (and optional `.blend`) blobs live alongside it.
//   - Snapshots deduplicate consecutive identical SHA-256 NIF bytes, write
//     atomically through QSaveFile, and create a Pre-Revert safety snapshot
//     before rolling back so a revert itself is always reversible.
class AssetVersionStore
{
public:
    struct AssetRevision
    {
        QString id;
        QDateTime timestamp;
        QString source;
        QString note;
        QString nifBlobPath;
        QString blendBlobPath;
        QString sha256;
        qint64 byteSize = 0;
        int vertexCount = 0;
        int triangleCount = 0;
        bool pinned = false;
    };

    /// Configured maximum number of unpinned revisions kept per asset (default 25).
    static int configuredMaxRevisions();

    /// Vault directory holding `manifest.json` and revision blobs for `liveNifPath`.
    static QString vaultDirFor(const QString& liveNifPath, const QString& historyRoot = QString());

    /// Look for a sibling `<basename>.blend` next to `nifOrExportPath`.
    static QString findSidecarBlend(const QString& nifOrExportPath);

    /// Captures a snapshot of `liveNifPath` (optionally pairing `blendSourcePath`).
    /// Deduplicates if identical bytes were already captured in the newest revision.
    /// Returns the revision id on success, or empty string on failure.
    static QString captureSnapshot(const QString& liveNifPath,
                                   const QString& source,
                                   const QString& note = QString(),
                                   const QString& blendSourcePath = QString(),
                                   bool pin = false,
                                   const QString& historyRoot = QString());

    /// Lists revisions ordered oldest -> newest.
    static QVector<AssetRevision> listRevisions(const QString& liveNifPath,
                                                const QString& historyRoot = QString());

    /// Atomically restores `revisionId` over `liveNifPath`, saving a
    /// "Pre-Revert Backup" of the current live file first.
    static bool revertToRevision(const QString& liveNifPath,
                                 const QString& revisionId,
                                 QString* error = nullptr,
                                 const QString& historyRoot = QString());

    /// Pins or unpins a revision so pruning never removes it.
    static bool pinRevision(const QString& liveNifPath,
                            const QString& revisionId,
                            bool pinned,
                            const QString& historyRoot = QString());

    /// Prunes oldest unpinned revisions exceeding `maxUnpinned` (revisions < 1 clamped to 1).
    static int pruneOldRevisions(const QString& liveNifPath,
                                 int maxUnpinned = -1,
                                 const QString& historyRoot = QString());
};

#endif // ASSETVERSIONSTORE_HPP
