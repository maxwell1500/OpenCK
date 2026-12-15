#include "strings.hpp"

#include <QDataStream>
#include <QtEndian>

Strings::Strings()
{

}

void Strings::load(QString filename, const FilePaths& paths, const QString& language)
{
    QString defaultLanguage = language;

    QFileInfo info(filename);
    QString filenameOnly = info.fileName();

    int extensionIndex = filenameOnly.lastIndexOf(".");
    QString filenameTrimmed = filenameOnly.remove(extensionIndex, filenameOnly.size() - extensionIndex);

    filename = filenameTrimmed + "_" + defaultLanguage;

    QDir dir = paths.dataDir;
    dir.cd("Strings");

    for (int i = 0; i < Type::NumTypes; i++)
    {
        QString stringsFilename = dir.absolutePath() + "/" + filename + "." + typeExtensions[i];

        QFile file(stringsFilename);

        if (!file.open(QIODevice::ReadOnly))
        {
            continue;
        }

        switch (i)
        {
        case Type::LString:
        {
            loadLStrings(file);
            break;
        }
        case Type::ILString:
        {
            loadILStrings(file);
            break;
        }
        case Type::DLString:
        {
            loadDLStrings(file);
            break;
        }
        }
    }
}

void Strings::loadTable(QFile& file, Type type)
{
    QVector<QString>& list = selectList(type);
    QHash<quint32, QString>& idMap = idMaps[type];
    list.clear();
    idMap.clear();

    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);

    quint32 count = 0;
    quint32 dataSize = 0;
    stream >> count >> dataSize;
    if (stream.status() != QDataStream::Ok || count > 5'000'000u)
        return;

    QVector<DirectoryEntry> entries;
    entries.reserve(static_cast<int>(count));
    for (quint32 i = 0; i < count; ++i)
    {
        DirectoryEntry e;
        stream >> e.id >> e.offset;
        if (stream.status() != QDataStream::Ok)
            return;
        entries.append(e);
    }

    const QByteArray dataBlock = file.readAll();
    const int dataLen = dataBlock.size();
    list.reserve(entries.size());
    idMap.reserve(entries.size());

    for (const DirectoryEntry& e : entries)
    {
        if (e.offset >= static_cast<quint32>(dataLen))
            continue;
        const int off = static_cast<int>(e.offset);
        QString text;
        if (type == Type::LString)
        {
            const int nul = dataBlock.indexOf('\0', off);
            const int len = (nul >= off) ? (nul - off) : (dataLen - off);
            text = QString::fromUtf8(dataBlock.constData() + off, len);
        }
        else
        {
            if (off + 4 > dataLen)
                continue;
            const quint32 len = qFromLittleEndian<quint32>(
                reinterpret_cast<const uchar*>(dataBlock.constData() + off));
            const int avail = dataLen - (off + 4);
            int strLen = static_cast<int>(qMin<quint64>(len, static_cast<quint64>(avail)));
            if (strLen > 0 && dataBlock.at(off + 4 + strLen - 1) == '\0')
                --strLen;
            text = QString::fromUtf8(dataBlock.constData() + off + 4, strLen);
        }
        idMap.insert(e.id, text);
        list.push_back(text);
    }
}

void Strings::loadLStrings(QFile& file)
{
    loadTable(file, Type::LString);
}

void Strings::loadILStrings(QFile& file)
{
    loadTable(file, Type::ILString);
}

void Strings::loadDLStrings(QFile& file)
{
    loadTable(file, Type::DLString);
}

unsigned int Strings::readHeader(QFile& file)
{
    QDataStream stream;
    stream.setDevice(&file);
    stream.setByteOrder(QDataStream::LittleEndian);

    quint32 count = 0;
    quint32 dataSize = 0;

    stream >> count;
    stream >> dataSize;

    stream.skipRawData(static_cast<int>(count) * 8);

    return count;
}

bool Strings::isEmpty() const
{
    for (int i = 0; i < NumTypes; ++i)
    {
        if (!selectList(static_cast<Type>(i)).isEmpty() || !idMaps[i].isEmpty())
            return false;
    }
    return true;
}

QString Strings::get(Type type, unsigned int index) const
{
    if (!idMaps[type].isEmpty())
        return idMaps[type].value(static_cast<quint32>(index));

    const QVector<QString>& stringlist = selectList(type);

    if (static_cast<unsigned int>(stringlist.size()) <= index)
    {
        return QString("");
    }
    else
    {
        return stringlist[index];
    }
}

bool Strings::set(Type type, unsigned int index, const QString& entry)
{
    if (!idMaps[type].isEmpty() && idMaps[type].contains(static_cast<quint32>(index)))
    {
        idMaps[type][static_cast<quint32>(index)] = entry;
        return true;
    }

    QVector<QString>& stringlist = selectList(type);

    if (static_cast<unsigned int>(stringlist.size()) > index)
    {
        stringlist[index] = entry;

        return true;
    }
    else
    {
        return false;
    }
}

unsigned int Strings::append(Type type, const QString& entry)
{
    QVector<QString>& stringlist = selectList(type);

    stringlist.push_back(entry);

    return stringlist.size() - 1;
}

bool Strings::remove(Type type, unsigned int index)
{
    QVector<QString>& stringlist = selectList(type);

    if (stringlist.size() > index)
    {
        stringlist.remove(index);

        return true;
    }
    else
    {
        return false;
    }
}

unsigned int Strings::find(Type type, const QString& entry)
{
    const QVector<QString>& stringlist = selectList(type);

    return static_cast<unsigned int>(stringlist.indexOf(entry));
}

QVector<QString>& Strings::selectList(Type type)
{
    switch (type)
    {
    case Type::LString:
    {
        return strings;
    }
    case Type::ILString:
    {
        return ilstrings;
    }
    case Type::DLString:
    {
        return dlstrings;
    }
    }

    return strings;
}

const QVector<QString>& Strings::selectList(Type type) const
{
    switch (type)
    {
    case Type::LString:
    {
        return strings;
    }
    case Type::ILString:
    {
        return ilstrings;
    }
    case Type::DLString:
    {
        return dlstrings;
    }
    }

    return strings;
}

bool Strings::save(QString filename, const FilePaths& paths, const QString& language)
{
    QFileInfo info(filename);
    QString filenameOnly = info.fileName();
    int extensionIndex = filenameOnly.lastIndexOf(".");
    QString filenameTrimmed = (extensionIndex >= 0) ? filenameOnly.left(extensionIndex) : filenameOnly;
    QString baseName = filenameTrimmed + "_" + language;

    QDir dir = paths.dataDir;
    if (!dir.exists("Strings"))
        dir.mkdir("Strings");
    dir.cd("Strings");

    for (int i = 0; i < Type::NumTypes; ++i)
    {
        const QVector<QString>& list = selectList(static_cast<Type>(i));
        if (list.isEmpty())
            continue;

        QString outPath = dir.absoluteFilePath(baseName + "." + typeExtensions[i]);
        QFile file(outPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            continue;

        QByteArray dataBlock;
        QVector<QPair<quint32, quint32>> directory;

        for (int idx = 0; idx < list.size(); ++idx)
        {
            quint32 offset = static_cast<quint32>(dataBlock.size());
            directory.append({static_cast<quint32>(idx + 1), offset});
            QByteArray utf8 = list[idx].toUtf8();
            if (i == Type::LString)
            {
                dataBlock.append(utf8);
                dataBlock.append('\0');
            }
            else
            {
                quint32 len = static_cast<quint32>(utf8.size() + 1);
                dataBlock.append(reinterpret_cast<const char*>(&len), 4);
                dataBlock.append(utf8);
                dataBlock.append('\0');
            }
        }

        QDataStream stream(&file);
        stream.setByteOrder(QDataStream::LittleEndian);
        quint32 count = static_cast<quint32>(directory.size());
        quint32 dataSize = static_cast<quint32>(dataBlock.size());
        stream << count << dataSize;

        for (const auto& entry : directory)
        {
            stream << entry.first << entry.second;
        }
        file.write(dataBlock);
        file.close();
    }
    return true;
}
