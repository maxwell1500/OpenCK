#include <QtTest/QtTest>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <cstring>

#include "libs/files/esm/imagespacerecord.hpp"
#include "libs/files/esm/effectshaderrecord.hpp"
#include "src/view/window/imgseditorwidget.hpp"
#include "src/view/window/efsheditorwidget.hpp"

namespace {

float readF32(const QByteArray& b, int off)
{
    float v = 0.0f;
    std::memcpy(&v, b.constData() + off, 4);
    return v;
}

void writeF32(QByteArray& b, int off, float v)
{
    std::memcpy(b.data() + off, &v, 4);
}

int findSub(const QVector<RawSubRecord>& subs, NAME tag)
{
    for (int i = 0; i < subs.size(); ++i)
        if (subs[i].name == tag)
            return i;
    return -1;
}

} // namespace

class TestM52Editors : public QObject
{
    Q_OBJECT

private slots:
    void testImgsEditorRoundTrip()
    {
        ImgsRecord rec;
        rec.editorId = QStringLiteral("M52TestImgs");
        rec.formId = 0x00001001u;

        RawSubRecord hnam;
        hnam.name = 'HNAM';
        hnam.data = QByteArray(36, '\0');
        writeF32(hnam.data, 0, 1.25f); // Eye Adapt Speed
        writeF32(hnam.data, 8, 0.75f); // Bloom Threshold
        rec.rawSubRecords.append(hnam);

        RawSubRecord cnam;
        cnam.name = 'CNAM';
        cnam.data = QByteArray(12, '\0');
        writeF32(cnam.data, 0, 1.1f); // Saturation
        writeF32(cnam.data, 4, 1.0f); // Brightness
        writeF32(cnam.data, 8, 1.2f); // Contrast
        rec.rawSubRecords.append(cnam);

        RawSubRecord tnam;
        tnam.name = 'TNAM';
        tnam.data = QByteArray(16, '\0');
        writeF32(tnam.data, 0, 0.35f);
        writeF32(tnam.data, 4, 0.8f);
        writeF32(tnam.data, 8, 0.5f);
        writeF32(tnam.data, 12, 0.2f);
        rec.rawSubRecords.append(tnam);

        ImgsEditorWidget widget(&rec);
        auto spins = widget.findChildren<QDoubleSpinBox*>();
        QVERIFY(spins.size() >= 19);
        QVERIFY(qAbs(spins[0]->value() - 1.25) < 0.005);
        spins[0]->setValue(2.50);

        const int hi = findSub(rec.rawSubRecords, 'HNAM');
        QVERIFY(hi >= 0);
        QVERIFY(qAbs(readF32(rec.rawSubRecords[hi].data, 0) - 2.50f) < 0.005f);
        QVERIFY(findSub(rec.rawSubRecords, 'DNAM') >= 0);
    }

    void testEfshEditorPreserves400ByteData()
    {
        EfshRecord rec;
        rec.editorId = QStringLiteral("M52TestEfsh");
        rec.formId = 0x00001002u;

        RawSubRecord data;
        data.name = 'DATA';
        data.data = QByteArray(400, '\0');
        data.data[399] = 0x5A; // sentinel tail byte must survive edits
        writeF32(data.data, 0x68, 12.0f); // particle birth rate
        rec.rawSubRecords.append(data);

        EfshEditorWidget widget(&rec);
        auto edits = widget.findChildren<QLineEdit*>();
        QVERIFY(!edits.isEmpty());
        edits[0]->setText(QStringLiteral("effects\\test_fill.dds"));
        emit edits[0]->editingFinished();

        const int iconIdx = findSub(rec.rawSubRecords, 'ICON');
        QVERIFY(iconIdx >= 0);
        QVERIFY(rec.rawSubRecords[iconIdx].data.startsWith("effects\\test_fill.dds"));

        const int di = findSub(rec.rawSubRecords, 'DATA');
        QVERIFY(di >= 0);
        QCOMPARE(rec.rawSubRecords[di].data.size(), 400);
        QCOMPARE(rec.rawSubRecords[di].data[399], char(0x5A));
        QVERIFY(qAbs(readF32(rec.rawSubRecords[di].data, 0x68) - 12.0f) < 0.01f);
    }
};

QTEST_MAIN(TestM52Editors)
#include "test_m52_editors.moc"
