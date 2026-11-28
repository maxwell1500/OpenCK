#include "bgsmfile.hpp"

#include <QFile>

namespace {

quint32 readU32(const QByteArray& bytes, int offset)
{
    return quint32(quint8(bytes[offset]))
         | (quint32(quint8(bytes[offset + 1])) << 8)
         | (quint32(quint8(bytes[offset + 2])) << 16)
         | (quint32(quint8(bytes[offset + 3])) << 24);
}

} // namespace

bool BgsmFile::decode(const QByteArray& bytes, Textures& out)
{
    if (bytes.size() < 63)
        return false;
    const QByteArray magic = bytes.left(4);
    if (magic != "BGSM" && magic != "BGEM")
        return false;
    if (readU32(bytes, 4) != 2)
        return false;

    out = Textures();
    QString* slotPtrs[3] = { &out.diffuse, &out.normal, &out.smoothSpec };
    int pos = 63;
    for (QString* slot : slotPtrs) {
        if (pos + 4 > bytes.size())
            return false;
        const quint32 len = readU32(bytes, pos);
        pos += 4;
        // A string length above the layout's own maximum means this is not the
        // file the offsets were measured on; refusing beats reading garbage.
        if (len > 260 || pos + int(len) > bytes.size())
            return false;
        if (len > 0) {
            QString s = QString::fromLatin1(bytes.constData() + pos, int(len));
            while (s.endsWith(QLatin1Char('\0')))
                s.chop(1);
            *slot = s;
        }
        pos += int(len);
    }
    return true;
}

bool BgsmFile::read(const QString& path, Textures& out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    return decode(f.readAll(), out);
}

QString BgsmFile::normalizeMaterialPath(const QString& nifPath)
{
    QString p = nifPath;
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int at = p.lastIndexOf(QStringLiteral("materials/"), -1, Qt::CaseInsensitive);
    return at >= 0 ? p.mid(at) : p;
}
