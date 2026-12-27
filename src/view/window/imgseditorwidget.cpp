#include "imgseditorwidget.hpp"
#include "rawsubrecordwidget.hpp"

#include "../../../libs/files/esm/imagespacerecord.hpp"

#include <QColor>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>
#include <cstring>

namespace {

int findRawSub(const QVector<RawSubRecord>& subs, NAME tag)
{
    for (int i = 0; i < subs.size(); ++i)
        if (subs[i].name == tag)
            return i;
    return -1;
}

RawSubRecord& ensureRawSub(QVector<RawSubRecord>& subs, NAME tag, int byteSize)
{
    const int idx = findRawSub(subs, tag);
    if (idx >= 0)
    {
        if (subs[idx].data.size() < byteSize)
            subs[idx].data.resize(byteSize);
        return subs[idx];
    }
    RawSubRecord r;
    r.name = tag;
    r.data = QByteArray(byteSize, '\0');
    subs.append(r);
    return subs.last();
}

float readF32(const QByteArray& bytes, int offset, float fallback = 0.0f)
{
    if (offset < 0 || offset + 4 > bytes.size()) return fallback;
    float v = fallback;
    std::memcpy(&v, bytes.constData() + offset, 4);
    return v;
}

void writeF32(QByteArray& bytes, int offset, float v)
{
    if (offset < 0 || offset + 4 > bytes.size()) return;
    std::memcpy(bytes.data() + offset, &v, 4);
}

quint32 readU32(const QByteArray& bytes, int offset, quint32 fallback = 0)
{
    if (offset < 0 || offset + 4 > bytes.size()) return fallback;
    quint32 v = fallback;
    std::memcpy(&v, bytes.constData() + offset, 4);
    return v;
}

void writeU32(QByteArray& bytes, int offset, quint32 v)
{
    if (offset < 0 || offset + 4 > bytes.size()) return;
    std::memcpy(bytes.data() + offset, &v, 4);
}

QDoubleSpinBox* makeFloatSpin(double lo, double hi, double step, QWidget* parent)
{
    auto* sb = new QDoubleSpinBox(parent);
    sb->setRange(lo, hi);
    sb->setSingleStep(step);
    sb->setDecimals(3);
    return sb;
}

} // namespace

ImgsEditorWidget::ImgsEditorWidget(ImgsRecord* record, QWidget* parent)
    : QWidget(parent)
    , m_record(record)
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    auto* tabs = new QTabWidget(this);

    auto* mainTab = new QWidget(tabs);
    auto* mainLayout = new QVBoxLayout(mainTab);

    // HDR (HNAM, 36B = 9 floats)
    auto* hdrGroup = new QGroupBox(tr("HDR (HNAM)"), mainTab);
    auto* hdrForm = new QFormLayout(hdrGroup);
    static const char* kHdrLabels[9] = {
        "Eye Adapt Speed", "Bloom Blur Radius", "Bloom Threshold",
        "Bloom Scale", "Target Lum Min", "Target Lum Max",
        "Sunlight Scale", "Sky Scale", "Eye Adapt Strength"
    };
    for (int i = 0; i < 9; ++i)
    {
        m_hnam[i] = makeFloatSpin(0.0, 100.0, 0.05, hdrGroup);
        hdrForm->addRow(tr(kHdrLabels[i]), m_hnam[i]);
    }
    mainLayout->addWidget(hdrGroup);

    // Cinematic (CNAM, 12B = 3 floats)
    auto* cinGroup = new QGroupBox(tr("Cinematic (CNAM)"), mainTab);
    auto* cinForm = new QFormLayout(cinGroup);
    static const char* kCinLabels[3] = {"Saturation", "Brightness", "Contrast"};
    for (int i = 0; i < 3; ++i)
    {
        m_cnam[i] = makeFloatSpin(0.0, 10.0, 0.05, cinGroup);
        cinForm->addRow(tr(kCinLabels[i]), m_cnam[i]);
    }
    mainLayout->addWidget(cinGroup);

    // Tint (TNAM, 16B = 4 floats)
    auto* tintGroup = new QGroupBox(tr("Tint (TNAM)"), mainTab);
    auto* tintForm = new QFormLayout(tintGroup);
    static const char* kTintLabels[4] = {"Amount", "Red", "Green", "Blue"};
    for (int i = 0; i < 4; ++i)
    {
        m_tnam[i] = makeFloatSpin(0.0, 1.0, 0.02, tintGroup);
        tintForm->addRow(tr(kTintLabels[i]), m_tnam[i]);
    }
    m_tintSwatch = new QLabel(tintGroup);
    m_tintSwatch->setMinimumHeight(20);
    m_tintSwatch->setFrameShape(QFrame::Box);
    tintForm->addRow(tr("Preview"), m_tintSwatch);
    mainLayout->addWidget(tintGroup);

    // Depth of Field (DNAM, 16B = 3 floats + u32 flags)
    auto* dofGroup = new QGroupBox(tr("Depth of Field (DNAM)"), mainTab);
    auto* dofForm = new QFormLayout(dofGroup);
    static const char* kDofLabels[3] = {"Strength", "Distance", "Range"};
    for (int i = 0; i < 3; ++i)
    {
        m_dnamFloat[i] = makeFloatSpin(0.0, 100000.0, 1.0, dofGroup);
        dofForm->addRow(tr(kDofLabels[i]), m_dnamFloat[i]);
    }
    m_dnamFlags = new QSpinBox(dofGroup);
    m_dnamFlags->setRange(0, 0x7FFFFFFF);
    dofForm->addRow(tr("Flags"), m_dnamFlags);
    mainLayout->addWidget(dofGroup);
    mainLayout->addStretch();

    tabs->addTab(mainTab, tr("Image Space"));

    m_rawWidget = new RawSubrecordWidget(tabs);
    tabs->addTab(m_rawWidget, tr("Raw Subrecords"));
    root->addWidget(tabs, 1);

    loadFromRecord();

    auto connectFloat = [this](QDoubleSpinBox* sb, bool isTint = false) {
        connect(sb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, isTint]() {
            if (m_updating) return;
            if (isTint) updateTintSwatch();
            applyToRecord();
        });
    };
    for (int i = 0; i < 9; ++i) connectFloat(m_hnam[i]);
    for (int i = 0; i < 3; ++i) connectFloat(m_cnam[i]);
    for (int i = 0; i < 4; ++i) connectFloat(m_tnam[i], true);
    for (int i = 0; i < 3; ++i) connectFloat(m_dnamFloat[i]);
    connect(m_dnamFlags, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() {
        if (m_updating) return;
        applyToRecord();
    });
}

void ImgsEditorWidget::loadFromRecord()
{
    m_updating = true;
    if (m_record)
    {
        const int hi = findRawSub(m_record->rawSubRecords, 'HNAM');
        if (hi >= 0)
            for (int i = 0; i < 9; ++i)
                m_hnam[i]->setValue(readF32(m_record->rawSubRecords[hi].data, i * 4, 0.0f));
        const int ci = findRawSub(m_record->rawSubRecords, 'CNAM');
        if (ci >= 0)
            for (int i = 0; i < 3; ++i)
                m_cnam[i]->setValue(readF32(m_record->rawSubRecords[ci].data, i * 4, 1.0f));
        const int ti = findRawSub(m_record->rawSubRecords, 'TNAM');
        if (ti >= 0)
            for (int i = 0; i < 4; ++i)
                m_tnam[i]->setValue(readF32(m_record->rawSubRecords[ti].data, i * 4, 0.0f));
        const int di = findRawSub(m_record->rawSubRecords, 'DNAM');
        if (di >= 0)
        {
            for (int i = 0; i < 3; ++i)
                m_dnamFloat[i]->setValue(readF32(m_record->rawSubRecords[di].data, i * 4, 0.0f));
            m_dnamFlags->setValue(static_cast<int>(readU32(m_record->rawSubRecords[di].data, 12, 0) & 0x7FFFFFFFu));
        }
        if (m_rawWidget)
            m_rawWidget->setSubrecords(m_record->rawSubRecords);
    }
    updateTintSwatch();
    m_updating = false;
}

void ImgsEditorWidget::updateTintSwatch()
{
    if (!m_tintSwatch) return;
    const int r = qBound(0, qRound(m_tnam[1]->value() * 255.0), 255);
    const int g = qBound(0, qRound(m_tnam[2]->value() * 255.0), 255);
    const int b = qBound(0, qRound(m_tnam[3]->value() * 255.0), 255);
    m_tintSwatch->setStyleSheet(
        QStringLiteral("background-color: rgb(%1,%2,%3);").arg(r).arg(g).arg(b));
}

void ImgsEditorWidget::applyToRecord()
{
    if (!m_record) return;
    auto& hnam = ensureRawSub(m_record->rawSubRecords, 'HNAM', 36);
    for (int i = 0; i < 9; ++i)
        writeF32(hnam.data, i * 4, static_cast<float>(m_hnam[i]->value()));

    auto& cnam = ensureRawSub(m_record->rawSubRecords, 'CNAM', 12);
    for (int i = 0; i < 3; ++i)
        writeF32(cnam.data, i * 4, static_cast<float>(m_cnam[i]->value()));

    auto& tnam = ensureRawSub(m_record->rawSubRecords, 'TNAM', 16);
    for (int i = 0; i < 4; ++i)
        writeF32(tnam.data, i * 4, static_cast<float>(m_tnam[i]->value()));

    auto& dnam = ensureRawSub(m_record->rawSubRecords, 'DNAM', 16);
    for (int i = 0; i < 3; ++i)
        writeF32(dnam.data, i * 4, static_cast<float>(m_dnamFloat[i]->value()));
    writeU32(dnam.data, 12, static_cast<quint32>(m_dnamFlags->value()));

    if (m_rawWidget)
        m_rawWidget->setSubrecords(m_record->rawSubRecords);
    emit recordChanged();
}
