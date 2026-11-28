#pragma once

#include <QString>
#include <QByteArray>

/// Fallout 4 material files (.bgsm / .bgem). The NIF records the material path
/// instead of a texture, so the diffuse map is only reachable through here.
/// Only the three texture slots are decoded: the rest of the file is per-type
/// shading parameters this renderer does not apply.
class BgsmFile
{
public:
    struct Textures {
        QString diffuse;
        QString normal;
        QString smoothSpec;
    };

    // Magic must be BGSM or BGEM and the version must be 2. The three
    // length-prefixed strings start at byte 63 (verified on every file of
    // "Fallout4 - Materials.ba2": version 2 throughout, slots 0/1/2 are
    // diffuse/normal/smoothspec, always empty or *.dds).
    static bool decode(const QByteArray& bytes, Textures& out);
    static bool read(const QString& path, Textures& out);

    // NIF material name -> install-relative path: keeps everything from the
    // last "materials/" onward (case-insensitive) with forward slashes, else
    // the name unchanged.
    static QString normalizeMaterialPath(const QString& nifPath);
};
