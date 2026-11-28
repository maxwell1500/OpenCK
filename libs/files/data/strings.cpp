#include "strings.hpp"

#include <QDataStream>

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

void Strings::loadLStrings(QFile& file)
{
    unsigned int count = readHeader(file);

    QByteArray all = file.readAll();

    QByteArrayList bytesList = all.split('\0');

    for (const auto& bytes : bytesList)
    {
        QString entry = QString::fromLatin1(bytes.data(), bytes.size());

        strings.push_back(entry);
    }
}

void Strings::loadILStrings(QFile& file)
{
    unsigned int count = readHeader(file);

    QByteArray all = file.readAll();

    QByteArrayList bytesList = all.split('\0');

    for (const auto& bytes : bytesList)
    {
        QString entry = QString::fromLatin1(bytes.data(), bytes.size());

        ilstrings.push_back(entry);
    }
}

void Strings::loadDLStrings(QFile& file)
{
    unsigned int count = readHeader(file);

    QByteArray all = file.readAll();

    QByteArrayList bytesList = all.split('\0');

    for (const auto& bytes : bytesList)
    {
        QString entry = QString::fromLatin1(bytes.data(), bytes.size());

        dlstrings.push_back(entry);
    }
}

unsigned int Strings::readHeader(QFile& file)
{
    QDataStream stream;
    stream.setDevice(&file);
    stream.setByteOrder(QDataStream::LittleEndian);

    quint32 count;
    quint32 dataSize;

    stream >> count;
    stream >> dataSize;

    stream.skipRawData(count * sizeof(int) * 2);

    return count;
}

QString Strings::get(Type type, unsigned int index) const
{
    const QVector<QString>& stringlist = selectList(type);

    if (stringlist.size() <= index)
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
    QVector<QString>& stringlist = selectList(type);

    if (stringlist.size() > index)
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
