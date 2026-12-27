#ifndef IMGSEDITORWIDGET_HPP
#define IMGSEDITORWIDGET_HPP

#include <QWidget>

struct ImgsRecord;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;
class RawSubrecordWidget;

// Structured editor for TES5 IMGS (Image Space) records.
// Edits HNAM (HDR, 36B), CNAM (Cinematic, 12B), TNAM (Tint, 16B), and
// DNAM (Depth of Field, 16B) directly inside ImgsRecord::rawSubRecords,
// preserving all other subrecords verbatim.
class ImgsEditorWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ImgsEditorWidget(ImgsRecord* record, QWidget* parent = nullptr);

    void applyToRecord();

signals:
    void recordChanged();

private:
    void loadFromRecord();
    void updateTintSwatch();

    ImgsRecord* m_record = nullptr;
    bool m_updating = false;

    QDoubleSpinBox* m_hnam[9] = {};
    QDoubleSpinBox* m_cnam[3] = {};
    QDoubleSpinBox* m_tnam[4] = {};
    QLabel* m_tintSwatch = nullptr;
    QDoubleSpinBox* m_dnamFloat[3] = {};
    QSpinBox* m_dnamFlags = nullptr;
    RawSubrecordWidget* m_rawWidget = nullptr;
};

#endif // IMGSEDITORWIDGET_HPP
