#ifndef EFSHEDITORWIDGET_HPP
#define EFSHEDITORWIDGET_HPP

#include <QColor>
#include <QWidget>

struct EfshRecord;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class RawSubrecordWidget;

// Structured editor for TES5 EFSH (Effect Shader) records.
// Edits texture paths (ICON/ICO2/NAM7/NAM8/NAM9) and core DATA fields
// (fill/edge colors, alpha fade timings, UV speeds, particle birth rate)
// while preserving the remaining 400-byte DATA payload verbatim.
class EfshEditorWidget : public QWidget
{
    Q_OBJECT

public:
    explicit EfshEditorWidget(EfshRecord* record, QWidget* parent = nullptr);

    void applyToRecord();

signals:
    void recordChanged();

private:
    void loadFromRecord();
    void updateSwatches();

    EfshRecord* m_record = nullptr;
    bool m_updating = false;

    QLineEdit* m_fillTex = nullptr;
    QLineEdit* m_partTex = nullptr;
    QLineEdit* m_holesTex = nullptr;
    QLineEdit* m_memPalette = nullptr;
    QLineEdit* m_partPalette = nullptr;

    QColor m_fillColor = Qt::white;
    QColor m_edgeColor = Qt::white;
    QLabel* m_fillSwatch = nullptr;
    QLabel* m_edgeSwatch = nullptr;

    QDoubleSpinBox* m_fillFadeIn = nullptr;
    QDoubleSpinBox* m_fillFullTime = nullptr;
    QDoubleSpinBox* m_fillFullRatio = nullptr;
    QDoubleSpinBox* m_fillUSpeed = nullptr;
    QDoubleSpinBox* m_fillVSpeed = nullptr;
    QDoubleSpinBox* m_edgeFalloff = nullptr;
    QDoubleSpinBox* m_particleBirthRate = nullptr;

    RawSubrecordWidget* m_rawWidget = nullptr;
};

#endif // EFSHEDITORWIDGET_HPP
