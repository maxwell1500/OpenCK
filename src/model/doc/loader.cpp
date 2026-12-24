#include "loader.hpp"

#include "document.hpp"
#include "documentstate.hpp"
#include "messages.hpp"
#include "../tools/reports.hpp"
#include "logger.hpp"

#include <iostream>
#include <stdexcept>
#include <QElapsedTimer>
#include <QThread>

Loader::Stage::Stage() :
    file(0), recordsLoaded(0), recordsLeft(false)
{
}

Loader::Loader()
{
    LOG_INFO("Loader initialized");
}

// Drives the load pipeline until either the queue is drained or ~15 ms of a
// batch have elapsed, then re-queues itself so queued progress signals reach
// the UI. Called from the mediator's tick timer and from the self-resume
// below; both land on the loader thread and are serialized there.
void Loader::load()
{
    if (documents.empty())
    {
        return;
    }

    QElapsedTimer budget;
    budget.start();

    while (!documents.empty())
    {
        auto it = documents.begin();
        Document* document = it->first;

        int size = static_cast<int>(document->getContentFiles().size());
        int editedIndex = size - 1;

        try
        {
            if (it->second.recordsLeft)
            {
                Messages messages(Message::Error);

                // Fast path: eagerly parse large TES4/Skyrim/FO4/Starfield files in
                // parallel across CPU cores using zero-copy memory-mapped GRUP slices.
                if (it->second.recordsLoaded == 0)
                {
                    int parallelLoaded = 0;
                    if (document->getData().loadAllParallel(messages, &parallelLoaded))
                    {
                        it->second.recordsLoaded = parallelLoaded;
                        it->second.recordsLeft = false;
                        for (Messages::Iterator messageIt = messages.begin(); messageIt != messages.end(); ++messageIt)
                        {
                            document->getReport()->add(*messageIt);
                            emit loadMessage(document, messageIt->message);
                        }
                        emit nextRecord(document, it->second.recordsLoaded);
                        continue;
                    }
                }

                int batch = 0;

                while (true)
                {
                    if (document->getData().continueLoading(messages))
                    {
                        LOG_INFO(QString("Batch loading complete for %1 (%2 records)")
                            .arg(document->getSavePath()).arg(it->second.recordsLoaded));
                        it->second.recordsLeft = false;
                        break;
                    }
                    ++(it->second.recordsLoaded);
                    ++batch;
                    // Yield once the time budget is spent so the UI gets its
                    // progress signals; the remaining records continue on the
                    // next event-loop pass.
                    if ((batch & 511) == 0 && budget.elapsed() > 30)
                    {
                        break;
                    }
                }

                for (Messages::Iterator messageIt = messages.begin(); messageIt != messages.end(); ++messageIt)
                {
                    document->getReport()->add(*messageIt);
                    emit loadMessage(document, messageIt->message);
                }

                emit nextRecord(document, it->second.recordsLoaded);

                if (it->second.recordsLeft)
                {
                    QMetaObject::invokeMethod(this, "load", Qt::QueuedConnection);
                    return;
                }

                continue;
            }

            if (it->second.file < size)
            {
                QString file = document->getContentFiles()[it->second.file];
                const bool isMaster = it->second.file != editedIndex;
                LOG_INFO(QString("Loading file: %1 (master=%2)").arg(file).arg(isMaster ? "yes" : "no"));
                int recordCount = document->getData().preload(file, isMaster);
                LOG_INFO(QString("File loaded: %1, %2 records").arg(file).arg(recordCount));

                // Masters are indexed-only (Data::preload builds a header
                // index and skips body parsing); their records materialize
                // on demand when the user opens them. Only the edited file
                // gets the eager record pass. recordCount is informational
                // (header HEDR value, sometimes 0); continueLoading() itself
                // reports EOF.
                it->second.recordsLeft = !isMaster;
                it->second.recordsLoaded = 0;

                emit nextStage(document, file, recordCount);
                ++(it->second.file);
                continue;
            }

            LOG_INFO(QString("All files loaded for %1").arg(document->getSavePath()));
            documents.erase(it);
            emit documentLoaded(document);
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(QString("Error loading %1: %2").arg(document->getSavePath()).arg(e.what()));
            documents.erase(it);
            emit documentNotLoaded(document, e.what());
        }
    }
}

void Loader::loadDocument(Document* document)
{
    documents.push_back(QPair<Document*, Stage>(document, Stage()));
}

void Loader::abortLoading(Document* document)
{
    for (auto it = documents.begin(); it != documents.end(); ++it)
    {
        if (it->first == document)
        {
            documents.erase(it);
            emit documentNotLoaded(document, "");
            break;
        }
    }
}

void Loader::discardDocument(Document* document)
{
    for (auto it = documents.begin(); it != documents.end(); ++it)
    {
        if (it->first == document)
        {
            documents.erase(it);
            break;
        }
    }
}

void Loader::clearDocuments()
{
    documents.clear();
}
