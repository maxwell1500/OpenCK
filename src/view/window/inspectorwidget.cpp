#include "inspectorwidget.hpp"

#include "../widgets/editorpropertygrid.hpp"
#include "../../libs/components/formcomponents.hpp"
#include "../../libs/components/component.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QTableWidget>
#include <QHeaderView>

InspectorWidget::InspectorWidget(QWidget* parent)
    : QWidget(parent)
    , m_scrollArea(nullptr)
    , m_grid(nullptr)
    , m_titleLabel(nullptr)
    , m_subRecordsTable(nullptr)
    , m_currentComponents(nullptr)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    m_titleLabel = new QLabel(tr("No record selected"), this);
    m_titleLabel->setProperty("role", "sectionHeader");
    headerRow->addWidget(m_titleLabel, 1);

    m_applyButton = new QPushButton(tr("Apply"), this);
    m_applyButton->setProperty("role", "primary");
    m_applyButton->setEnabled(false);
    m_applyButton->setToolTip(tr("Apply edited property values to the selected record"));
    connect(m_applyButton, &QPushButton::clicked, this, [this]() {
        if (m_grid)
            m_grid->apply();
    });
    headerRow->addWidget(m_applyButton);
    layout->addLayout(headerRow);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setProperty("role", "muted");
    m_summaryLabel->setWordWrap(true);
    m_summaryLabel->setVisible(false);
    layout->addWidget(m_summaryLabel);

    m_emptyHintLabel = new QLabel(
        tr("Select a record in the Object Window or a reference in the Render Window to inspect its properties."),
        this);
    m_emptyHintLabel->setProperty("role", "muted");
    m_emptyHintLabel->setWordWrap(true);
    layout->addWidget(m_emptyHintLabel);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_grid = new openck::EditorPropertyGrid(m_scrollArea);
    m_scrollArea->setWidget(m_grid);
    m_scrollArea->setVisible(false);
    layout->addWidget(m_scrollArea, 1);

    m_subRecordsTable = new QTableWidget(this);
    m_subRecordsTable->setColumnCount(2);
    m_subRecordsTable->setHorizontalHeaderLabels({"Field", "Value"});
    m_subRecordsTable->horizontalHeader()->setStretchLastSection(true);
    m_subRecordsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_subRecordsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_subRecordsTable->setMaximumHeight(150);
    m_subRecordsTable->setVisible(false);
    layout->addWidget(m_subRecordsTable);
}

InspectorWidget::~InspectorWidget() = default;

void InspectorWidget::onRecordSelected(int categoryId, int recordIndex, const QString& editorId)
{
    Q_UNUSED(categoryId);
    Q_UNUSED(recordIndex);

    m_titleLabel->setText(tr("Record: %1").arg(editorId));
    if (m_summaryLabel) { m_summaryLabel->clear(); m_summaryLabel->setVisible(false); }
    m_subRecordsTable->setVisible(false);
}

void InspectorWidget::clear()
{
    m_currentComponents = nullptr;
    m_currentFormIdKey.clear();
    m_titleLabel->setText(tr("No record selected"));
    if (m_summaryLabel) { m_summaryLabel->clear(); m_summaryLabel->setVisible(false); }
    m_grid->setComponents({});
    if (m_emptyHintLabel) m_emptyHintLabel->setVisible(true);
    if (m_scrollArea) m_scrollArea->setVisible(false);
    if (m_applyButton) m_applyButton->setEnabled(false);
    m_subRecordsTable->setVisible(false);
}

void InspectorWidget::showComponents(openck::FormComponents* components, const QString& title,
                                     const QString& summary)
{
    m_currentComponents = components;
    m_currentFormIdKey = title;
    m_titleLabel->setText(title);
    if (m_summaryLabel)
    {
        m_summaryLabel->setText(summary);
        m_summaryLabel->setVisible(!summary.isEmpty());
    }

    if (components)
    {
        std::vector<Component*> componentPtrs;
        componentPtrs.reserve(components->size());
        for (const auto& c : components->all())
        {
            componentPtrs.push_back(c.get());
        }
        m_grid->setComponents(componentPtrs);
        if (m_emptyHintLabel) m_emptyHintLabel->setVisible(false);
        if (m_scrollArea) m_scrollArea->setVisible(true);
        if (m_applyButton) m_applyButton->setEnabled(true);
    }
    else
    {
        m_grid->setComponents({});
        if (m_emptyHintLabel) m_emptyHintLabel->setVisible(true);
        if (m_scrollArea) m_scrollArea->setVisible(false);
        if (m_applyButton) m_applyButton->setEnabled(false);
    }

    m_subRecordsTable->setVisible(false);
}
