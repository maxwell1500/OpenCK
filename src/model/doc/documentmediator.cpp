#include "documentmediator.hpp"

#include "../tools/assetresolver.hpp"
#include "../../view/messageboxhelper.hpp"
#include "logger.hpp"

DocumentMediator::DocumentMediator()
{
    LOG_INFO("DocumentMediator initializing...");
    loader.moveToThread(&loaderThread);
    loaderThread.start();

    // The tick timer lives on the mediator's (main) thread and drives the
    // loader through a queued connection, so no timer is ever owned by the
    // loader thread itself. Destroying a timer started in another thread
    // QFATALs in Qt ("Cannot send events to objects owned by a different
    // thread"), so the loader must not own one.
    tickTimer.setInterval(20);
    connect(&tickTimer, &QTimer::timeout, &loader, &Loader::load);
    tickTimer.start();

    connect(&loader, &Loader::documentLoaded,
        this, &DocumentMediator::documentLoaded);

    connect(&loader, &Loader::documentNotLoaded,
        this, &DocumentMediator::documentNotLoaded);

    connect(this, &DocumentMediator::loadRequest, 
        &loader, &Loader::loadDocument);

    connect(&loader, &Loader::nextStage,
        this, [this](Document* document, const QString& name, int records) {
            if (ownsDocument(document))
                emit nextStage(document, name, records);
        });

    connect(&loader, &Loader::nextRecord, this, [this](Document* document, int records) {
        if (ownsDocument(document))
            emit nextRecord(document, records);
    });

    connect(this, &DocumentMediator::cancelLoading, 
        &loader, &Loader::abortLoading);

    connect(&loader, &Loader::loadMessage, 
        this, [this](Document* document, const QString& message) {
            if (ownsDocument(document))
                emit loadMessage(document, message);
        });
    
    LOG_INFO("DocumentMediator initialized");
}

DocumentMediator::~DocumentMediator()
{
    LOG_INFO("DocumentMediator shutting down...");
    tickTimer.stop();
    loaderThread.quit();
    loaderThread.wait();
    LOG_INFO("DocumentMediator shut down");
}

void DocumentMediator::clearFiles()
{
    LOG_INFO(QString("Clearing %1 document(s)").arg(documents.size()));
    // Wait for the loader thread to drop its raw Document* pointers before
    // releasing the shared_ptrs that own them.
    QMetaObject::invokeMethod(&loader, [this]() { loader.clearDocuments(); },
                              Qt::BlockingQueuedConnection);
    documents.clear();
    AssetResolver::clearResolveCache();
}

void DocumentMediator::addDocument(const QStringList& files, const QString& savePath, bool isNew,
                                   GameId gameId, const QString& dataDir, const QString& programDir)
{
    LOG_INFO(QString("Adding document for %1: %2 files, isNew=%3")
        .arg(FilePaths::gameName(gameId)).arg(files.size()).arg(isNew ? "true" : "false"));
    insertDocument(makeDocument(files, savePath, isNew, NewPluginOptions(), pathsFor(gameId, dataDir, programDir)));
}

void DocumentMediator::addDocument(const QStringList& files, const QString& savePath, bool isNew,
                                   const NewPluginOptions& options)
{
    LOG_INFO(QString("Adding configured document: %1 files, isNew=%2")
        .arg(files.size()).arg(isNew ? "true" : "false"));
    insertDocument(makeDocument(files, savePath, isNew, options));
}

Document* DocumentMediator::makeDocument(const QStringList& files, const QString& savePath, bool isNew,
                                         const NewPluginOptions& options, const FilePaths& paths)
{
    LOG_DEBUG(QString("Creating document with %1 files").arg(files.size()));
    Document* doc = new Document(files, savePath, isNew, options, paths);

    return doc;
}

void DocumentMediator::insertDocument(Document* document)
{
    LOG_DEBUG(QString("Inserting document: %1").arg(document->getSavePath()));
    documents.push_back(std::shared_ptr<Document>(document));

    emit loadRequest(document);
}

Document* DocumentMediator::getDocument(int index)
{
    LOG_DEBUG(QString("Getting document at index %1 (total: %2)").arg(index).arg(documents.size()));
    if (documents.size() <= index)
    {
        return nullptr;
    }

    return documents[index].get();
}

Document* DocumentMediator::getCurrentDocument()
{
    if (documents.isEmpty())
    {
        return nullptr;
    }

    Document* doc = documents.last().get();
    LOG_DEBUG(QString("Getting current document: %1").arg(doc->getSavePath()));
    return doc;
}

bool DocumentMediator::saveFile(const QString& path)
{
    LOG_INFO(QString("Saving file to: %1").arg(path));
    if (documents.empty())
    {
        LOG_ERROR("Cannot save: no document open");
        msgBoxCritical("No file open, cannot save.");
        return false;
    }
    if (path.trimmed().isEmpty())
    {
        LOG_INFO("Save cancelled: no path selected");
        return false;
    }
    Document* document = documents.back().get();
    if (!document->save(path))
    {
        const QString reason = document->lastSaveError();
        LOG_ERROR(QString("Save failed for %1: %2").arg(path, reason));
        msgBoxCritical(QString("Failed to save '%1'.\n%2").arg(path, reason));
        return false;
    }
    LOG_INFO("File saved successfully");
    return true;
}

void DocumentMediator::setPaths(const FilePaths& filePaths)
{
    paths = filePaths;
}

void DocumentMediator::documentLoaded(Document* document)
{
    if (!ownsDocument(document))
        return;
    emit loadingStopped(document, true, QString(""));
}

void DocumentMediator::documentNotLoaded(Document* document, const QString& error)
{
    if (!ownsDocument(document))
        return;
    emit loadingStopped(document, false, error);

    if (error.isEmpty())
        removeDocument(document);
}

bool DocumentMediator::ownsDocument(Document* document) const
{
    for (const auto& owned : documents)
    {
        if (owned.get() == document)
            return true;
    }
    return false;
}

void DocumentMediator::removeDocument(Document* document)
{
    int index = -1;

    for (int i = 0; i < documents.length(); i++)
    {
        if (documents[i].get() == document)
        {
            index = i;
        }
    }

    if (index < 0)
        return;

    QMetaObject::invokeMethod(&loader, [this, document]() { loader.discardDocument(document); },
                              Qt::BlockingQueuedConnection);
    documents.remove(index);
    if (documents.isEmpty())
        AssetResolver::clearResolveCache();
}
