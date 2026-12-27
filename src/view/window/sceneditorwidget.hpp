#ifndef SCENEDITORWIDGET_HPP
#define SCENEDITORWIDGET_HPP

#include <QVector>
#include <QWidget>

#include "../../../libs/files/esm/scenrecord.hpp"
#include "../../model/tools/scenephasemodel.hpp"

class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QTableWidget;
class RawSubrecordWidget;
class SceneTimelineWidget;

// Interactive editor for TES5 SCEN records backed directly by ScenRecord.
// Every edit calls applyToRecord() so saving writes real HNAM/ALID/ANAM
// subrecords in verified Skyrim SE on-disk order.
class ScenEditorWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ScenEditorWidget(ScenRecord* record, QWidget* parent = nullptr);

    const ScenData& sceneData() const { return m_data; }

signals:
    void sceneChanged();

private:
    void syncTimelineFromData();
    void syncDataFromTimeline();
    void refreshAllViews();
    void refreshPhasesTable();
    void refreshActorsTable();
    void refreshActionsTable();
    void applyToRecord();

    ScenRecord* m_record = nullptr;
    ScenData m_data;
    QVector<ScenePhase> m_timelinePhases;
    bool m_updating = false;

    QSpinBox* m_flagsSpin = nullptr;
    QLineEdit* m_questEdit = nullptr;
    SceneTimelineWidget* m_timeline = nullptr;
    QTableWidget* m_phasesTable = nullptr;
    QTableWidget* m_actorsTable = nullptr;
    QTableWidget* m_actionsTable = nullptr;
    RawSubrecordWidget* m_rawWidget = nullptr;
};

#endif // SCENEDITORWIDGET_HPP
