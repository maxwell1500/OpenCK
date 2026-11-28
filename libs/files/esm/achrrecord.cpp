#include "achrrecord.hpp"
#include "esmreader.hpp"
#include "esmwriter.hpp"
#include "../../components/tier1_components.hpp"

void AchrRecord::initComponents()
{
    components.clear();
}

void AchrRecord::load(ESMReader& esm, bool)
{
    esm.readHeader(); formId = esm.currentFormId();
    initComponents();
    while (esm.isRecLeft())
    {
        NAME sub = esm.readNSubHeader();
        bool handled = false;
        for (auto& c : components.all())
        {
            if (c->canHandle(sub))
            {
                c->handleSubrecord(sub, esm);
                handled = true;
                break;
            }
        }
        if (handled) continue;

        switch (sub)
        {
            case 'EDID': editorId = esm.readZString(); hasEdid = true; break;
            default:
            {
                RawSubRecord raw;
                raw.name = sub;
                esm.readRawSubData(raw.data);
                if (sub == 'NAME' && raw.data.size() >= 4)
                {
                    baseId = *reinterpret_cast<const quint32*>(raw.data.constData());
                }
                else if (sub == 'DATA' && raw.data.size() >= 24)
                {
                    const float* f = reinterpret_cast<const float*>(raw.data.constData());
                    posX = f[0]; posY = f[1]; posZ = f[2];
                    rotX = f[3]; rotY = f[4]; rotZ = f[5];
                }
                else if (sub == 'XSCL' && raw.data.size() >= 4)
                {
                    scale = *reinterpret_cast<const float*>(raw.data.constData());
                }
                else if (sub == 'XESP')
                {
                    initiallyDisabled = true;
                }
                rawSubRecords.push_back(raw);
                break;
            }
        }
    }
}

void AchrRecord::save(ESMWriter& esm) const
{
    if (hasEdid || !editorId.isEmpty())
        esm.writeSubZString('EDID', editorId);

    for (const auto& raw : rawSubRecords)
    {
        esm.writeRawSubRecord(raw);
    }
}

void AchrRecord::blank()
{
    editorId.clear();
    formId = 0;
    baseId = 0;
    posX = posY = posZ = 0.0f;
    rotX = rotY = rotZ = 0.0f;
    scale = 1.0f;
    initiallyDisabled = false;
    rawSubRecords.clear();
    hasEdid = false;
    initComponents();
}

void AchrRecord::applyTransform(float px, float py, float pz,
                                float rx, float ry, float rz, float s)
{
    posX = px; posY = py; posZ = pz;
    rotX = rx; rotY = ry; rotZ = rz;
    scale = s;

    bool hasData = false;
    for (auto& raw : rawSubRecords)
    {
        if (raw.name == 'DATA' && raw.data.size() >= 24)
        {
            float* f = reinterpret_cast<float*>(raw.data.data());
            f[0] = px; f[1] = py; f[2] = pz;
            f[3] = rx; f[4] = ry; f[5] = rz;
            hasData = true;
        }
        else if (raw.name == 'XSCL' && raw.data.size() >= 4)
        {
            float* f = reinterpret_cast<float*>(raw.data.data());
            f[0] = s;
        }
    }

    if (!hasData)
    {
        RawSubRecord d;
        d.name = 'DATA';
        d.data.resize(24);
        float* f = reinterpret_cast<float*>(d.data.data());
        f[0] = px; f[1] = py; f[2] = pz;
        f[3] = rx; f[4] = ry; f[5] = rz;
        rawSubRecords.push_back(d);
    }
}