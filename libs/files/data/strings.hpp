#ifndef STRINGS_H
#define STRINGS_H

#include "../filepaths.hpp"

#include <QHash>
#include <QString>
#include <QVector>

class Strings
{
public:
    enum Type
    {
        LString,
        ILString,
        DLString,

        NumTypes
    };

    Strings();

    void load(QString filename, const FilePaths& paths, const QString& language = "English");
    bool save(QString filename, const FilePaths& paths, const QString& language = "English");

    bool isEmpty() const;
    QString get(Type type, unsigned int index) const;
    bool set(Type type, unsigned int index, const QString& entry);
    unsigned int append(Type type, const QString& entry);
    bool remove(Type type, unsigned int index);
    unsigned int find(Type type, const QString& entry);

private:
    QString typeExtensions[NumTypes]
    {
        "STRINGS",
        "ILSTRINGS",
        "DLSTRINGS"
    };

    void loadTable(QFile& file, Type type);
    void loadLStrings(QFile& file);
    void loadILStrings(QFile& file);
    void loadDLStrings(QFile& file);

    unsigned int readHeader(QFile& file);

    QVector<QString>& selectList(Type type);
    const QVector<QString>& selectList(Type type) const;

    QVector<QString> strings;
    QVector<QString> ilstrings;
    QVector<QString> dlstrings;
    QHash<quint32, QString> idMaps[NumTypes];

    struct DirectoryEntry
    {
        quint32 id = 0;
        quint32 offset = 0;
    };
};

#endif // STRINGS_H