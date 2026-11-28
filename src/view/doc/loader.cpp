#include "loader.hpp"
#include "../../model/doc/document.hpp"
#include "../../../ui/ui_loaderdialog.h"

#include <QApplication>
#include <QFileInfo>

LoaderDialog::LoaderDialog(QWidget* parent) :
    QDialog(parent),
    ui(new Ui::loaderdialog)
{
    aborted = false;
    ui->setupUi(this);
    setWindowModality(Qt::ApplicationModal);
    setWindowFlags((windowFlags() | Qt::WindowStaysOnTopHint) & ~Qt::WindowContextHelpButtonHint);
}

LoaderDialog::~LoaderDialog()
{
    delete ui;
}

void LoaderDialog::assign(Document* document)
{
    this->document = document;

    const QString displayName = QFileInfo(document->getSavePath()).fileName();
    setWindowTitle(tr("Loading %1").arg(displayName.isEmpty() ? document->getSavePath() : displayName));

    int size = static_cast<int>(document->getContentFiles().size()) + 1;
    if (document->isNewFile())
    {
        size--;
    }

    ui->fileProgressBar->setMinimum(0);
    ui->fileProgressBar->setMaximum(size > 0 ? size : 1);
    ui->fileProgressBar->setValue(0);

    ui->recordProgressBar->setRange(0, 0);
    ui->recordLabel->setText(tr("Indexing master files..."));

    connect(ui->buttonBox, SIGNAL(rejected()), this, SLOT(cancel()));

    setFixedSize(460, 225);

    show();
    raise();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

void LoaderDialog::nextStage(const QString& name, int records)
{
    ui->fileLabel->setText(QFileInfo(name).fileName());

    ui->fileProgressBar->setValue(ui->fileProgressBar->value() + 1);

    if (records > 0)
    {
        ui->recordProgressBar->setRange(0, records);
        ui->recordProgressBar->setValue(0);
        ui->recordLabel->setText(tr("0 / %1").arg(records));
    }
    else
    {
        ui->recordProgressBar->setRange(0, 0);
        ui->recordLabel->setText(tr("Indexing records..."));
    }

    totalRecords = records;
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

void LoaderDialog::nextRecord(int records)
{
    if (totalRecords > 0 && records <= totalRecords)
    {
        ui->recordProgressBar->setValue(records);

        ui->recordLabel->setText(tr("%1 / %2").arg(records).arg(totalRecords));
    }
}

void LoaderDialog::abort(const QString& err)
{
    aborted = true;
    error = err;
}

void LoaderDialog::cancel()
{
    if (!aborted)
    {
        emit cancel(document);
    }
    else
    {
        emit close(document);
    }

    reject();
}

void LoaderView::add(Document* document)
{
    LoaderDialog* dialog = new LoaderDialog();
    dialog->assign(document);

    connect(dialog, SIGNAL(cancel(Document*)),
        this, SIGNAL(cancel(Document*)));

    connect(dialog, SIGNAL(close(Document*)),
        this, SIGNAL(close(Document*)));

    documents.insert(document, dialog);
}

void LoaderView::loadingStopped(Document* document, bool completed, const QString& error)
{
    auto it = documents.begin();

    for (; it != documents.end(); ++it)
    {
        if (it.key() == document)
        {
            break;
        }
    }

    if (it == documents.end())
    {
        return;
    }

    if (completed || error.isEmpty())
    {
        delete it.value();
        documents.erase(it);
    }
    else
    {
        it.value()->abort(error);
        documents.erase(it);
    }
}

void LoaderView::nextStage(Document* document, const QString& name, int totalRecords)
{
    auto it = documents.find(document);

    if (it != documents.end())
    {
        it.value()->nextStage(name, totalRecords);
    }
}

void LoaderView::nextRecord(Document* document, int records)
{
    auto it = documents.find(document);

    if (it != documents.end())
    {
        it.value()->nextRecord(records);
    }
}
