#include "sceneditorwidget.hpp"
#include "rawsubrecordwidget.hpp"
#include "scenetimelinewidget.hpp"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

quint32 parseHexU32(const QString& text, bool* okOut = nullptr)
{
    QString trimmed = text.trimmed();
    if (trimmed.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        trimmed = trimmed.mid(2);
    if (trimmed.isEmpty())
    {
        if (okOut) *okOut = true;
        return 0;
    }
    return trimmed.toUInt(okOut, 16);
}

QString fmtHexU32(quint32 v)
{
    return QStringLiteral("%1").arg(v, 8, 16, QLatin1Char('0')).toUpper();
}

} // namespace

ScenEditorWidget::ScenEditorWidget(ScenRecord* record, QWidget* parent)
    : QWidget(parent)
    , m_record(record)
{
    if (m_record)
        m_record->parseData(m_data);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    // Header bar: scene flags (FNAM) and owning quest FormID (PNAM).
    auto* headerRow = new QHBoxLayout();
    headerRow->addWidget(new QLabel(tr("Scene Flags (FNAM):"), this));
    m_flagsSpin = new QSpinBox(this);
    m_flagsSpin->setRange(0, 0x7FFFFFFF);
    m_flagsSpin->setValue(static_cast<int>(m_data.sceneFlags & 0x7FFFFFFFu));
    headerRow->addWidget(m_flagsSpin);

    headerRow->addSpacing(12);
    headerRow->addWidget(new QLabel(tr("Quest FormID (PNAM):"), this));
    m_questEdit = new QLineEdit(fmtHexU32(m_data.questFormId), this);
    m_questEdit->setMaximumWidth(120);
    m_questEdit->setPlaceholderText(QStringLiteral("00000000"));
    headerRow->addWidget(m_questEdit);
    headerRow->addStretch();
    root->addLayout(headerRow);

    // Interactive phase timeline synced to m_data.phases.
    m_timeline = new SceneTimelineWidget(&m_timelinePhases, this);
    root->addWidget(m_timeline);

    auto* tabs = new QTabWidget(this);

    // --- Phases tab ---
    auto* phasesTab = new QWidget(tabs);
    auto* phasesLayout = new QVBoxLayout(phasesTab);
    m_phasesTable = new QTableWidget(0, 2, phasesTab);
    m_phasesTable->setHorizontalHeaderLabels({tr("Phase Name (NAM0)"), tr("Width (WNAM)")});
    m_phasesTable->horizontalHeader()->setStretchLastSection(true);
    phasesLayout->addWidget(m_phasesTable);
    auto* phasesBtns = new QHBoxLayout();
    auto* addPhaseBtn = new QPushButton(tr("Add Phase"), phasesTab);
    auto* remPhaseBtn = new QPushButton(tr("Remove Selected"), phasesTab);
    phasesBtns->addWidget(addPhaseBtn);
    phasesBtns->addWidget(remPhaseBtn);
    phasesBtns->addStretch();
    phasesLayout->addLayout(phasesBtns);
    tabs->addTab(phasesTab, tr("Phases"));

    // --- Actors tab ---
    auto* actorsTab = new QWidget(tabs);
    auto* actorsLayout = new QVBoxLayout(actorsTab);
    m_actorsTable = new QTableWidget(0, 3, actorsTab);
    m_actorsTable->setHorizontalHeaderLabels({tr("Alias ID (ALID)"), tr("Flags (LNAM)"), tr("Behavior (DNAM)")});
    m_actorsTable->horizontalHeader()->setStretchLastSection(true);
    actorsLayout->addWidget(m_actorsTable);
    auto* actorsBtns = new QHBoxLayout();
    auto* addActorBtn = new QPushButton(tr("Add Actor"), actorsTab);
    auto* remActorBtn = new QPushButton(tr("Remove Selected"), actorsTab);
    actorsBtns->addWidget(addActorBtn);
    actorsBtns->addWidget(remActorBtn);
    actorsBtns->addStretch();
    actorsLayout->addLayout(actorsBtns);
    tabs->addTab(actorsTab, tr("Actors"));

    // --- Actions tab ---
    auto* actionsTab = new QWidget(tabs);
    auto* actionsLayout = new QVBoxLayout(actionsTab);
    m_actionsTable = new QTableWidget(0, 7, actionsTab);
    m_actionsTable->setHorizontalHeaderLabels({
        tr("Type"), tr("Name"), tr("Actor ALID"), tr("Start"), tr("End"),
        tr("Topic / Pkg Hex"), tr("Timer (s)")
    });
    m_actionsTable->horizontalHeader()->setStretchLastSection(true);
    actionsLayout->addWidget(m_actionsTable);
    auto* actionsBtns = new QHBoxLayout();
    auto* addActionBtn = new QPushButton(tr("Add Action"), actionsTab);
    auto* remActionBtn = new QPushButton(tr("Remove Selected"), actionsTab);
    actionsBtns->addWidget(addActionBtn);
    actionsBtns->addWidget(remActionBtn);
    actionsBtns->addStretch();
    actionsLayout->addLayout(actionsBtns);
    tabs->addTab(actionsTab, tr("Actions"));

    // --- Raw subrecords tab ---
    m_rawWidget = new RawSubrecordWidget(tabs);
    tabs->addTab(m_rawWidget, tr("Raw Subrecords"));

    root->addWidget(tabs, 1);

    refreshAllViews();

    // Header signals.
    connect(m_flagsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (m_updating) return;
        m_data.sceneFlags = static_cast<quint32>(val);
        applyToRecord();
    });
    connect(m_questEdit, &QLineEdit::editingFinished, this, [this]() {
        if (m_updating) return;
        bool ok = false;
        const quint32 fid = parseHexU32(m_questEdit->text(), &ok);
        if (ok)
        {
            m_data.questFormId = fid;
            applyToRecord();
        }
    });

    // Timeline -> ScenData.
    connect(m_timeline, &SceneTimelineWidget::phasesChanged, this, [this]() {
        if (m_updating) return;
        syncDataFromTimeline();
        applyToRecord();
        refreshPhasesTable();
    });

    // Phases table buttons & inline edits.
    connect(addPhaseBtn, &QPushButton::clicked, this, [this]() {
        ScenPhaseData p;
        p.name = tr("Phase %1").arg(m_data.phases.size() + 1);
        p.width = 200;
        m_data.phases.append(p);
        applyToRecord();
        refreshAllViews();
    });
    connect(remPhaseBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_phasesTable->currentRow();
        if (row < 0 || row >= m_data.phases.size()) return;
        m_data.phases.removeAt(row);
        applyToRecord();
        refreshAllViews();
    });
    connect(m_phasesTable, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (m_updating || row < 0 || row >= m_data.phases.size()) return;
        auto* item = m_phasesTable->item(row, col);
        if (!item) return;
        if (col == 0)
            m_data.phases[row].name = item->text();
        else if (col == 1)
            m_data.phases[row].width = qMax<quint32>(1, item->text().toUInt());
        applyToRecord();
        syncTimelineFromData();
        m_timeline->update();
    });

    // Actors table buttons & inline edits.
    connect(addActorBtn, &QPushButton::clicked, this, [this]() {
        ScenActorData a;
        a.aliasId = static_cast<quint32>(m_data.actors.size());
        a.behaviorFlags = 0x1A;
        m_data.actors.append(a);
        applyToRecord();
        refreshActorsTable();
    });
    connect(remActorBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_actorsTable->currentRow();
        if (row < 0 || row >= m_data.actors.size()) return;
        m_data.actors.removeAt(row);
        applyToRecord();
        refreshActorsTable();
    });
    connect(m_actorsTable, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (m_updating || row < 0 || row >= m_data.actors.size()) return;
        auto* item = m_actorsTable->item(row, col);
        if (!item) return;
        if (col == 0) m_data.actors[row].aliasId = item->text().toUInt();
        else if (col == 1) m_data.actors[row].flags = item->text().toUInt();
        else if (col == 2) m_data.actors[row].behaviorFlags = item->text().toUInt();
        applyToRecord();
    });

    // Actions table buttons & inline edits.
    connect(addActionBtn, &QPushButton::clicked, this, [this]() {
        ScenActionData act;
        act.type = ScenActionData::Dialogue;
        act.name = tr("Action %1").arg(m_data.actions.size() + 1);
        act.index = ++m_data.lastActionIndex;
        act.startPhase = 0;
        act.endPhase = m_data.phases.isEmpty() ? 0 : static_cast<quint32>(m_data.phases.size() - 1);
        if (!m_data.actors.isEmpty())
            act.actorAliasId = m_data.actors.first().aliasId;
        m_data.actions.append(act);
        applyToRecord();
        refreshActionsTable();
    });
    connect(remActionBtn, &QPushButton::clicked, this, [this]() {
        const int row = m_actionsTable->currentRow();
        if (row < 0 || row >= m_data.actions.size()) return;
        m_data.actions.removeAt(row);
        applyToRecord();
        refreshActionsTable();
    });
    connect(m_actionsTable, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (m_updating || row < 0 || row >= m_data.actions.size()) return;
        auto* item = m_actionsTable->item(row, col);
        if (!item) return;
        ScenActionData& act = m_data.actions[row];
        if (col == 0)
        {
            const QString t = item->text().trimmed().toLower();
            if (t.startsWith(QLatin1Char('p')) || t == QStringLiteral("1"))
                act.type = ScenActionData::Package;
            else if (t.startsWith(QLatin1Char('t')) || t == QStringLiteral("2"))
                act.type = ScenActionData::Timer;
            else
                act.type = ScenActionData::Dialogue;
        }
        else if (col == 1) act.name = item->text();
        else if (col == 2) act.actorAliasId = item->text().toUInt();
        else if (col == 3) act.startPhase = item->text().toUInt();
        else if (col == 4) act.endPhase = item->text().toUInt();
        else if (col == 5)
        {
            bool ok = false;
            const quint32 fid = parseHexU32(item->text(), &ok);
            if (ok)
            {
                if (act.type == ScenActionData::Package)
                    act.packageFormId = fid;
                else
                    act.topicFormId = fid;
            }
        }
        else if (col == 6)
        {
            act.timerSeconds = item->text().toFloat();
        }
        applyToRecord();
    });
}

void ScenEditorWidget::syncTimelineFromData()
{
    m_timelinePhases.clear();
    double cursor = 0.0;
    for (const ScenPhaseData& p : m_data.phases)
    {
        ScenePhase tp;
        tp.name = p.name;
        const double dur = qMax(0.25, static_cast<double>(p.width) / 200.0);
        tp.startTime = cursor;
        tp.endTime = cursor + dur;
        m_timelinePhases.append(tp);
        cursor = tp.endTime;
    }
    if (m_timeline)
        m_timeline->setPhases(&m_timelinePhases);
}

void ScenEditorWidget::syncDataFromTimeline()
{
    QVector<ScenPhaseData> rebuilt;
    rebuilt.reserve(m_timelinePhases.size());
    for (int i = 0; i < m_timelinePhases.size(); ++i)
    {
        ScenPhaseData p = (i < m_data.phases.size()) ? m_data.phases[i] : ScenPhaseData{};
        p.name = m_timelinePhases[i].name;
        p.width = qMax<quint32>(1, static_cast<quint32>(qRound(m_timelinePhases[i].duration() * 200.0)));
        rebuilt.append(p);
    }
    m_data.phases = rebuilt;
}

void ScenEditorWidget::refreshAllViews()
{
    m_updating = true;
    m_flagsSpin->setValue(static_cast<int>(m_data.sceneFlags & 0x7FFFFFFFu));
    m_questEdit->setText(fmtHexU32(m_data.questFormId));
    syncTimelineFromData();
    m_updating = false;
    refreshPhasesTable();
    refreshActorsTable();
    refreshActionsTable();
    if (m_record && m_rawWidget)
        m_rawWidget->setSubrecords(m_record->rawSubRecords);
}

void ScenEditorWidget::refreshPhasesTable()
{
    m_updating = true;
    m_phasesTable->setRowCount(m_data.phases.size());
    for (int i = 0; i < m_data.phases.size(); ++i)
    {
        m_phasesTable->setItem(i, 0, new QTableWidgetItem(m_data.phases[i].name));
        m_phasesTable->setItem(i, 1, new QTableWidgetItem(QString::number(m_data.phases[i].width)));
    }
    m_updating = false;
}

void ScenEditorWidget::refreshActorsTable()
{
    m_updating = true;
    m_actorsTable->setRowCount(m_data.actors.size());
    for (int i = 0; i < m_data.actors.size(); ++i)
    {
        m_actorsTable->setItem(i, 0, new QTableWidgetItem(QString::number(m_data.actors[i].aliasId)));
        m_actorsTable->setItem(i, 1, new QTableWidgetItem(QString::number(m_data.actors[i].flags)));
        m_actorsTable->setItem(i, 2, new QTableWidgetItem(QString::number(m_data.actors[i].behaviorFlags)));
    }
    m_updating = false;
}

void ScenEditorWidget::refreshActionsTable()
{
    m_updating = true;
    m_actionsTable->setRowCount(m_data.actions.size());
    for (int i = 0; i < m_data.actions.size(); ++i)
    {
        const ScenActionData& a = m_data.actions[i];
        const QString typeStr = (a.type == ScenActionData::Package) ? QStringLiteral("Package")
                              : (a.type == ScenActionData::Timer)   ? QStringLiteral("Timer")
                                                                    : QStringLiteral("Dialogue");
        const quint32 targetFid = (a.type == ScenActionData::Package) ? a.packageFormId : a.topicFormId;
        m_actionsTable->setItem(i, 0, new QTableWidgetItem(typeStr));
        m_actionsTable->setItem(i, 1, new QTableWidgetItem(a.name));
        m_actionsTable->setItem(i, 2, new QTableWidgetItem(QString::number(a.actorAliasId)));
        m_actionsTable->setItem(i, 3, new QTableWidgetItem(QString::number(a.startPhase)));
        m_actionsTable->setItem(i, 4, new QTableWidgetItem(QString::number(a.endPhase)));
        m_actionsTable->setItem(i, 5, new QTableWidgetItem(fmtHexU32(targetFid)));
        m_actionsTable->setItem(i, 6, new QTableWidgetItem(QString::number(a.timerSeconds, 'f', 2)));
    }
    m_updating = false;
}

void ScenEditorWidget::applyToRecord()
{
    if (!m_record) return;
    m_record->applyData(m_data);
    if (m_rawWidget)
        m_rawWidget->setSubrecords(m_record->rawSubRecords);
    emit sceneChanged();
}
