#include "warningsdockwidget.hpp"

#include "../../model/doc/messages.hpp"
#include "../../model/tools/reports.hpp"

#include <QButtonGroup>
#include <QHeaderView>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QFileDialog>
#include <QMessageBox>

WarningsDockWidget::WarningsDockWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
}

void WarningsDockWidget::setupUI()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    // Compact filter & action header bar
    auto* headerLayout = new QHBoxLayout();
    headerLayout->setSpacing(4);

    auto* sevGroup = new QButtonGroup(this);
    sevGroup->setExclusive(true);

    mAllBtn = new QPushButton(tr("All"), this);
    mAllBtn->setCheckable(true);
    mAllBtn->setChecked(true);
    sevGroup->addButton(mAllBtn, 0);
    headerLayout->addWidget(mAllBtn);

    mErrorsBtn = new QPushButton(tr("Errors"), this);
    mErrorsBtn->setCheckable(true);
    sevGroup->addButton(mErrorsBtn, 1);
    headerLayout->addWidget(mErrorsBtn);

    mWarningsBtn = new QPushButton(tr("Warnings"), this);
    mWarningsBtn->setCheckable(true);
    sevGroup->addButton(mWarningsBtn, 2);
    headerLayout->addWidget(mWarningsBtn);

    mFilterEdit = new QLineEdit(this);
    mFilterEdit->setPlaceholderText(tr("Filter messages or records..."));
    mFilterEdit->setClearButtonEnabled(true);
    headerLayout->addWidget(mFilterEdit, 1);

    mClearButton = new QPushButton(tr("Clear"), this);
    headerLayout->addWidget(mClearButton);

    mExportButton = new QPushButton(tr("Export Report..."), this);
    mExportButton->setToolTip(tr("Write the validation messages to a tab-separated report file"));
    headerLayout->addWidget(mExportButton);

    layout->addLayout(headerLayout);

    mTable = new QTableWidget(this);
    mTable->setColumnCount(3);
    mTable->setHorizontalHeaderLabels({"Level", "Message", "Record"});
    mTable->horizontalHeader()->setStretchLastSection(true);
    mTable->setAlternatingRowColors(true);
    mTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->verticalHeader()->setVisible(false);
    layout->addWidget(mTable, 1);

    connect(sevGroup, &QButtonGroup::idClicked, this, [this](int id) {
        mSeverityFilter = id;
        applyFilters();
    });
    connect(mFilterEdit, &QLineEdit::textChanged, this, &WarningsDockWidget::applyFilters);
    connect(mClearButton, &QPushButton::clicked, this, &WarningsDockWidget::clear);
    connect(mExportButton, &QPushButton::clicked, this, &WarningsDockWidget::onExport);
    connect(mTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (QTableWidgetItem* recItem = mTable->item(row, 2))
        {
            const QString id = recItem->text().trimmed();
            if (!id.isEmpty())
                emit recordDoubleClicked(id);
        }
    });
}

void WarningsDockWidget::addMessage(const Message& message)
{
    mStoredMessages.append(message);

    const int row = mTable->rowCount();
    mTable->insertRow(row);

    auto* levelItem = new QTableWidgetItem(Message::toString(message.level));
    levelItem->setData(Qt::UserRole, static_cast<int>(message.level));
    auto* msgItem = new QTableWidgetItem(message.message);
    auto* recordItem = new QTableWidgetItem(message.id.getId());

    if (message.level == Message::Error || message.level == Message::Critical)
        levelItem->setForeground(QColor(0xf4, 0x87, 0x71));
    else if (message.level == Message::Warning)
        levelItem->setForeground(QColor(0xdc, 0xdc, 0xaa));

    mTable->setItem(row, 0, levelItem);
    mTable->setItem(row, 1, msgItem);
    mTable->setItem(row, 2, recordItem);

    applyFilters();
}

void WarningsDockWidget::setMessages(const Messages& messages)
{
    clear();
    for (auto it = messages.begin(); it != messages.end(); ++it)
        addMessage(*it);
}

void WarningsDockWidget::clear()
{
    mStoredMessages.clear();
    mTable->setRowCount(0);
}

int WarningsDockWidget::count() const
{
    return mTable->rowCount();
}

void WarningsDockWidget::applyFilters()
{
    const QString query = mFilterEdit ? mFilterEdit->text().trimmed() : QString();
    for (int row = 0; row < mTable->rowCount(); ++row)
    {
        auto* levelItem = mTable->item(row, 0);
        auto* msgItem = mTable->item(row, 1);
        auto* recItem = mTable->item(row, 2);
        const int lvl = levelItem ? levelItem->data(Qt::UserRole).toInt() : 0;

        bool matchSev = true;
        if (mSeverityFilter == 1)
            matchSev = (lvl == Message::Error || lvl == Message::Critical);
        else if (mSeverityFilter == 2)
            matchSev = (lvl == Message::Warning);

        bool matchText = query.isEmpty()
            || (msgItem && msgItem->text().contains(query, Qt::CaseInsensitive))
            || (recItem && recItem->text().contains(query, Qt::CaseInsensitive));

        mTable->setRowHidden(row, !(matchSev && matchText));
    }
}

void WarningsDockWidget::onExport()
{
    if (mStoredMessages.isEmpty())
    {
        QMessageBox::information(this, tr("Export Report"),
            tr("No validation messages to export.\nRun Validate first."));
        return;
    }

    const QString path = QFileDialog::getSaveFileName(this, tr("Export Validation Report"),
        QString(), tr("Tab-Separated Report (*.tsv *.txt);;All Files (*)"));
    if (path.isEmpty())
        return;

    if (ReportExport::exportMessages(path, mStoredMessages))
    {
        QMessageBox::information(this, tr("Export Report"),
            tr("Report written to:\n%1\n\n%2 message(s)").arg(path).arg(mStoredMessages.size()));
    }
    else
    {
        QMessageBox::warning(this, tr("Export Report"),
            tr("Could not write the report file."));
    }
}
