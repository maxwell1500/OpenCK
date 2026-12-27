#include "efsheditorwidget.hpp"
#include "rawsubrecordwidget.hpp"

#include "../../../libs/files/esm/effectshaderrecord.hpp"

#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>
#include <cstring>

namespace {

int findSub(const QVector<RawSubRecord>& subs, NAME tag)
{
    for (int i = 0; i < subs.size(); ++i)
        if (subs[i].name == tag)
            return i;
    return -1;
}

RawSubRecord& ensureSub(QVector<RawSubRecord>& subs, NAME tag, int minSize)
{
    const int idx = findSub(subs, tag);
    if (idx >= 0)
    {
        if (subs[idx].data.size() < minSize)
            subs[idx].data.resize(minSize);
        return subs[idx];
    }
    RawSubRecord r;
    r.name = tag;
    r.data = QByteArray(minSize, '\0');
    subs.append(r);
    return subs.last();
}

QString readZ(const QVector<RawSubRecord>& subs, NAME tag)
{
    const int idx = findSub(subs, tag);
    if (idx < 0) return {};
    const QByteArray& b = subs[idx].data;
    const int nul = b.indexOf('\0');
    return QString::fromUtf8(nul >= 0 ? b.left(nul) : b);
}

void writeZ(QVector<RawSubRecord>& subs, NAME tag, const QString& s)
{
    QByteArray out = s.toUtf8();
    out.append('\0');
    auto& r = ensureSub(subs, tag, 1);
    r.data = out;
}

float readF32(const QByteArray& b, int off, float fallback = 0.0f)
{
    if (off < 0 || off + 4 > b.size()) return fallback;
    float v = fallback;
    std::memcpy(&v, b.constData() + off, 4);
    return v;
}

void writeF32(QByteArray& b, int off, float v)
{
    if (off < 0 || off + 4 > b.size()) return;
    std::memcpy(b.data() + off, &v, 4);
}

QColor readRgba(const QByteArray& b, int off)
{
    if (off < 0 || off + 4 > b.size()) return Qt::white;
    return QColor(static_cast<unsigned char>(b[off]),
                  static_cast<unsigned char>(b[off + 1]),
                  static_cast<unsigned char>(b[off + 2]),
                  static_cast<unsigned char>(b[off + 3]));
}

void writeRgba(QByteArray& b, int off, const QColor& c)
{
    if (off < 0 || off + 4 > b.size()) return;
    b[off]     = static_cast<char>(c.red());
    b[off + 1] = static_cast<char>(c.green());
    b[off + 2] = static_cast<char>(c.blue());
    b[off + 3] = static_cast<char>(c.alpha());
}

QDoubleSpinBox* makeSpin(double lo, double hi, double step, QWidget* parent)
{
    auto* sb = new QDoubleSpinBox(parent);
    sb->setRange(lo, hi);
    sb->setSingleStep(step);
    sb->setDecimals(3);
    return sb;
}

} // namespace

EfshEditorWidget::EfshEditorWidget(EfshRecord* record, QWidget* parent)
    : QWidget(parent)
    , m_record(record)
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    auto* tabs = new QTabWidget(this);

    auto* mainTab = new QWidget(tabs);
    auto* mainLayout = new QVBoxLayout(mainTab);

    auto* texGroup = new QGroupBox(tr("Textures"), mainTab);
    auto* texForm = new QFormLayout(texGroup);
    m_fillTex = new QLineEdit(texGroup);
    m_partTex = new QLineEdit(texGroup);
    m_holesTex = new QLineEdit(texGroup);
    m_memPalette = new QLineEdit(texGroup);
    m_partPalette = new QLineEdit(texGroup);
    texForm->addRow(tr("Fill Texture (ICON)"), m_fillTex);
    texForm->addRow(tr("Particle Texture (ICO2)"), m_partTex);
    texForm->addRow(tr("Holes Texture (NAM7)"), m_holesTex);
    texForm->addRow(tr("Membrane Palette (NAM8)"), m_memPalette);
    texForm->addRow(tr("Particle Palette (NAM9)"), m_partPalette);
    mainLayout->addWidget(texGroup);

    auto* dataGroup = new QGroupBox(tr("Shader Parameters (DATA)"), mainTab);
    auto* dataForm = new QFormLayout(dataGroup);

    auto* fillRow = new QHBoxLayout();
    m_fillSwatch = new QLabel(dataGroup);
    m_fillSwatch->setMinimumSize(48, 20);
    m_fillSwatch->setFrameShape(QFrame::Box);
    auto* fillBtn = new QPushButton(tr("Pick Fill Color…"), dataGroup);
    fillRow->addWidget(m_fillSwatch);
    fillRow->addWidget(fillBtn);
    fillRow->addStretch();
    dataForm->addRow(tr("Fill Color"), fillRow);

    auto* edgeRow = new QHBoxLayout();
    m_edgeSwatch = new QLabel(dataGroup);
    m_edgeSwatch->setMinimumSize(48, 20);
    m_edgeSwatch->setFrameShape(QFrame::Box);
    auto* edgeBtn = new QPushButton(tr("Pick Edge Color…"), dataGroup);
    edgeRow->addWidget(m_edgeSwatch);
    edgeRow->addWidget(edgeBtn);
    edgeRow->addStretch();
    dataForm->addRow(tr("Edge Color"), edgeRow);

    m_fillFadeIn = makeSpin(0.0, 100.0, 0.05, dataGroup);
    m_fillFullTime = makeSpin(0.0, 100.0, 0.05, dataGroup);
    m_fillFullRatio = makeSpin(0.0, 1.0, 0.05, dataGroup);
    m_fillUSpeed = makeSpin(-10.0, 10.0, 0.05, dataGroup);
    m_fillVSpeed = makeSpin(-10.0, 10.0, 0.05, dataGroup);
    m_edgeFalloff = makeSpin(0.0, 100.0, 0.1, dataGroup);
    m_particleBirthRate = makeSpin(0.0, 1000.0, 1.0, dataGroup);

    dataForm->addRow(tr("Fill Alpha Fade In (s)"), m_fillFadeIn);
    dataForm->addRow(tr("Fill Full Alpha Time (s)"), m_fillFullTime);
    dataForm->addRow(tr("Fill Full Alpha Ratio"), m_fillFullRatio);
    dataForm->addRow(tr("Fill U Speed"), m_fillUSpeed);
    dataForm->addRow(tr("Fill V Speed"), m_fillVSpeed);
    dataForm->addRow(tr("Edge Falloff"), m_edgeFalloff);
    dataForm->addRow(tr("Particle Birth Rate"), m_particleBirthRate);
    mainLayout->addWidget(dataGroup);
    mainLayout->addStretch();

    tabs->addTab(mainTab, tr("Effect Shader"));
    m_rawWidget = new RawSubrecordWidget(tabs);
    tabs->addTab(m_rawWidget, tr("Raw Subrecords"));
    root->addWidget(tabs, 1);

    loadFromRecord();

    auto hookText = [this](QLineEdit* le) {
        connect(le, &QLineEdit::editingFinished, this, [this]() {
            if (!m_updating) applyToRecord();
        });
    };
    hookText(m_fillTex);
    hookText(m_partTex);
    hookText(m_holesTex);
    hookText(m_memPalette);
    hookText(m_partPalette);

    auto hookSpin = [this](QDoubleSpinBox* sb) {
        connect(sb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this]() {
            if (!m_updating) applyToRecord();
        });
    };
    hookSpin(m_fillFadeIn);
    hookSpin(m_fillFullTime);
    hookSpin(m_fillFullRatio);
    hookSpin(m_fillUSpeed);
    hookSpin(m_fillVSpeed);
    hookSpin(m_edgeFalloff);
    hookSpin(m_particleBirthRate);

    connect(fillBtn, &QPushButton::clicked, this, [this]() {
        const QColor chosen = QColorDialog::getColor(m_fillColor, this, tr("Fill Color"),
                                                     QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) return;
        m_fillColor = chosen;
        updateSwatches();
        applyToRecord();
    });
    connect(edgeBtn, &QPushButton::clicked, this, [this]() {
        const QColor chosen = QColorDialog::getColor(m_edgeColor, this, tr("Edge Color"),
                                                     QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) return;
        m_edgeColor = chosen;
        updateSwatches();
        applyToRecord();
    });
}

void EfshEditorWidget::loadFromRecord()
{
    m_updating = true;
    if (m_record)
    {
        m_fillTex->setText(readZ(m_record->rawSubRecords, 'ICON'));
        m_partTex->setText(readZ(m_record->rawSubRecords, 'ICO2'));
        m_holesTex->setText(readZ(m_record->rawSubRecords, 'NAM7'));
        m_memPalette->setText(readZ(m_record->rawSubRecords, 'NAM8'));
        m_partPalette->setText(readZ(m_record->rawSubRecords, 'NAM9'));

        const int di = findSub(m_record->rawSubRecords, 'DATA');
        if (di >= 0)
        {
            const QByteArray& d = m_record->rawSubRecords[di].data;
            m_fillColor = readRgba(d, 0x04);
            m_fillFadeIn->setValue(readF32(d, 0x08, 0.0f));
            m_fillFullTime->setValue(readF32(d, 0x0C, 0.0f));
            m_fillFullRatio->setValue(readF32(d, 0x10, 1.0f));
            m_fillUSpeed->setValue(readF32(d, 0x20, 0.0f));
            m_fillVSpeed->setValue(readF32(d, 0x24, 0.0f));
            m_edgeFalloff->setValue(readF32(d, 0x28, 1.0f));
            m_edgeColor = readRgba(d, 0x2C);
            m_particleBirthRate->setValue(readF32(d, 0x68, 0.0f));
        }
        if (m_rawWidget)
            m_rawWidget->setSubrecords(m_record->rawSubRecords);
    }
    updateSwatches();
    m_updating = false;
}

void EfshEditorWidget::updateSwatches()
{
    m_fillSwatch->setStyleSheet(
        QStringLiteral("background-color: rgb(%1,%2,%3);")
            .arg(m_fillColor.red()).arg(m_fillColor.green()).arg(m_fillColor.blue()));
    m_edgeSwatch->setStyleSheet(
        QStringLiteral("background-color: rgb(%1,%2,%3);")
            .arg(m_edgeColor.red()).arg(m_edgeColor.green()).arg(m_edgeColor.blue()));
}

void EfshEditorWidget::applyToRecord()
{
    if (!m_record) return;
    writeZ(m_record->rawSubRecords, 'ICON', m_fillTex->text());
    writeZ(m_record->rawSubRecords, 'ICO2', m_partTex->text());
    writeZ(m_record->rawSubRecords, 'NAM7', m_holesTex->text());
    writeZ(m_record->rawSubRecords, 'NAM8', m_memPalette->text());
    writeZ(m_record->rawSubRecords, 'NAM9', m_partPalette->text());

    auto& data = ensureSub(m_record->rawSubRecords, 'DATA', 400);
    writeRgba(data.data, 0x04, m_fillColor);
    writeF32(data.data, 0x08, static_cast<float>(m_fillFadeIn->value()));
    writeF32(data.data, 0x0C, static_cast<float>(m_fillFullTime->value()));
    writeF32(data.data, 0x10, static_cast<float>(m_fillFullRatio->value()));
    writeF32(data.data, 0x20, static_cast<float>(m_fillUSpeed->value()));
    writeF32(data.data, 0x24, static_cast<float>(m_fillVSpeed->value()));
    writeF32(data.data, 0x28, static_cast<float>(m_edgeFalloff->value()));
    writeRgba(data.data, 0x2C, m_edgeColor);
    writeF32(data.data, 0x68, static_cast<float>(m_particleBirthRate->value()));

    if (m_rawWidget)
        m_rawWidget->setSubrecords(m_record->rawSubRecords);
    emit recordChanged();
}
