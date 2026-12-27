#include "nifviewportwidget.hpp"

#include "gizmomath.hpp"

#include <QtOpenGLWidgets/QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QWheelEvent>
#include <QResizeEvent>
#include <QPaintEvent>
#include <QFileDialog>
#include <QPainter>
#include <QFont>

#include "../../libs/files/nif/nifparser.hpp"
#include "../../libs/files/nif/nifskinning.hpp"
#include "../../libs/files/nif/matfile.hpp"
#include "../../libs/files/nif/bgsmfile.hpp"
#include "../../libs/files/nif/ddsdecoder.hpp"
#include "../../libs/files/nifanim/nifanimation.hpp"
#include "../../libs/files/nif/particle/particleeffects.hpp"
#include "model/tools/nifanimationstate.hpp"
#include "particlesystem.hpp"
#include "particlerenderer.hpp"
#include "logger.hpp"

#include "../../model/tools/assetresolver.hpp"
#include "../../model/tools/assetversionstore.hpp"
#include "../../model/tools/roomboundtool.hpp"
#include "../../model/tools/viewportsim.hpp"
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLContext>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>
#include <QVector2D>
#include <QToolBar>
#include <QVBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QComboBox>
#include <QOpenGLTexture>
#include <QSlider>
#include <QHBoxLayout>
#include <QImage>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDataStream>
#include <QTreeWidget>
#include <QSplitter>
#include <QActionGroup>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMenu>
#include <QToolButton>
#include <algorithm>
#include <limits>
#include <vector>
#include <QWidgetAction>
#include <QFormLayout>
#include "../widgets/iconhelper.hpp"
#include "assethistorydialog.hpp"
#include "mesheditordialog.hpp"
#include <cmath>
#include <cstddef>
#include <functional>

namespace {

// Resolves a NIF's texture reference to a file on disk: as given, then beside
// the NIF, then through the data dir's archives. Morrowind NIFs name the .tga
// while the shipped archives carry the .dds, so that sibling is the last try.
QString resolveNifTexture(const QString& rel, const QString& dataDir, const QString& nifDir)
{
    if (rel.isEmpty())
        return QString();

    QString norm = rel;
    norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (norm.startsWith(QLatin1Char('/')))
        norm.remove(0, 1);

    const int texIdx = norm.indexOf(QLatin1String("textures/"), 0, Qt::CaseInsensitive);
    if (texIdx > 0)
        norm = norm.mid(texIdx);

    if (QFileInfo::exists(norm))
        return norm;
    if (QFileInfo::exists(rel))
        return rel;
    if (!nifDir.isEmpty()) {
        // Beside the NIF, one level up, and in the Data dir a meshes/ path
        // sits under (loose mod installs put textures there, not in archives).
        const QStringList candidates{
            nifDir + "/" + QFileInfo(norm).fileName(),
            nifDir + "/../" + norm,
            nifDir + "/../../Data/" + norm,
        };
        for (const QString& cand : candidates) {
            if (QFileInfo::exists(cand))
                return cand;
        }
    }
    if (dataDir.isEmpty())
        return QString();

    auto lookup = [&dataDir](const QString& path) {
        QString r = AssetResolver::resolveOrExtract(path, dataDir);
        if (r.isEmpty() && !path.startsWith(QLatin1String("textures/"), Qt::CaseInsensitive))
        {
            r = AssetResolver::resolveOrExtract(QStringLiteral("textures/") + path, dataDir);
        }
        return r;
    };

    QString resolved = lookup(norm);
    if (resolved.isEmpty() && norm.endsWith(QLatin1String(".tga"), Qt::CaseInsensitive))
        resolved = lookup(norm.left(norm.size() - 4) + QLatin1String(".dds"));
    return resolved;
}

// Minimal TGA loader (uncompressed RGB types 2, and RLE types 10), 24/32-bit.
// Qt's QImage cannot decode TGA, a common Bethesda asset format.
QImage loadTga(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QImage();

    QByteArray data = file.readAll();
    file.close();
    if (data.size() < 18) return QImage();

    const quint8 imageType = static_cast<quint8>(data[2]);
    if (imageType != 2 && imageType != 10) return QImage();

    const quint16 width = *reinterpret_cast<const quint16*>(data.constData() + 12);
    const quint16 height = *reinterpret_cast<const quint16*>(data.constData() + 14);
    const quint8 pixelDepth = static_cast<quint8>(data[16]);
    if (width == 0 || height == 0 || (pixelDepth != 24 && pixelDepth != 32)) {
        return QImage();
    }

    const int bytesPerPixel = pixelDepth / 8;
    const bool originTopLeft = (static_cast<quint8>(data[17]) & 0x20) != 0;
    const int idLength = static_cast<quint8>(data[0]);
    int pos = 18 + idLength;

    QImage img(width, height, QImage::Format_ARGB32);
    const int pixelCount = width * height;

    QVector<quint8> pixels;
    pixels.reserve(pixelCount * bytesPerPixel);

    if (imageType == 10) {
        // RLE
        int decoded = 0;
        while (decoded < pixelCount && pos + 1 < data.size()) {
            const quint8 packet = static_cast<quint8>(data[pos++]);
            const int count = (packet & 0x7F) + 1;
            if (packet & 0x80) {
                for (int i = 0; i < count && pos + bytesPerPixel <= data.size(); ++i) {
                    for (int b = 0; b < bytesPerPixel; ++b) pixels.append(data[pos + b]);
                }
                pos += bytesPerPixel;
            } else {
                for (int i = 0; i < count && pos + count * bytesPerPixel <= data.size(); ++i) {
                    for (int b = 0; b < bytesPerPixel; ++b) pixels.append(data[pos + i * bytesPerPixel + b]);
                }
                pos += count * bytesPerPixel;
            }
            decoded += count;
        }
    } else {
        const int needed = pixelCount * bytesPerPixel;
        if (data.size() - pos < needed) return QImage();
        pixels.resize(needed);
        memcpy(pixels.data(), data.constData() + pos, needed);
    }

    int p = 0;
    for (int y = 0; y < height; ++y) {
        const int row = originTopLeft ? y : (height - 1 - y);
        for (int x = 0; x < width; ++x) {
            if (p + bytesPerPixel > pixels.size()) break;
            const quint8 b = pixels[p + 0];
            const quint8 g = pixels[p + 1];
            const quint8 r = pixels[p + 2];
            const quint8 a = (bytesPerPixel == 4) ? pixels[p + 3] : 255;
            img.setPixel(x, row, qRgba(r, g, b, a));
            p += bytesPerPixel;
        }
    }
    return img;
}


static const char* overlayVertexShaderSrc = R"(
    #version 130
    in vec3 aPos;
    in vec3 aColor;
    uniform mat4 mvp;
    out vec3 vColor;
    void main() {
        gl_Position = mvp * vec4(aPos, 1.0);
        vColor = aColor;
    }
)";

static const char* overlayFragmentShaderSrc = R"(
    #version 130
    in vec3 vColor;
    uniform float uAlpha;
    out vec4 FragColor;
    void main() {
        FragColor = vec4(vColor, uAlpha);
    }
)";

} // namespace

void OverlayVBO::build(const QVector<OverlayVertex>& vertices, unsigned int mode) {
    if (!buffer.isCreated()) buffer.create();
    buffer.bind();
    buffer.allocate(vertices.constData(), vertices.size() * sizeof(OverlayVertex));
    buffer.release();
    vertexCount = vertices.size();
    primitiveMode = mode;
    dirty = false;
}

void OverlayVBO::stage(const QVector<OverlayVertex>& vertices, unsigned int mode) {
    pending = vertices;
    primitiveMode = mode;   // remembered so paint rebuilds with the same topology
    dirty = true;
}

void OverlayVBO::draw(QOpenGLShaderProgram* shader, const QMatrix4x4& mvp) {
    if (vertexCount == 0 || !shader) return;
    shader->bind();
    shader->setUniformValue("mvp", mvp);
    shader->setUniformValue("uAlpha", alpha);
    buffer.bind();
    shader->setAttributeBuffer(0, GL_FLOAT, offsetof(OverlayVertex, position), 3, sizeof(OverlayVertex));
    shader->enableAttributeArray(0);
    shader->setAttributeBuffer(1, GL_FLOAT, offsetof(OverlayVertex, color), 3, sizeof(OverlayVertex));
    shader->enableAttributeArray(1);
    glDrawArrays(primitiveMode, 0, vertexCount);
    shader->disableAttributeArray(0);
    shader->disableAttributeArray(1);
    buffer.release();
    shader->release();
}

void OverlayVBO::clear() {
    if (buffer.isCreated()) buffer.destroy();
    vertexCount = 0;
    dirty = true;
}
void TerrainMeshVBO::stage(const QVector<TerrainVertex>& vertices) {
    pending = vertices;
    dirty = true;
}

void TerrainMeshVBO::build(const QVector<TerrainVertex>& vertices) {
    if (vertices.isEmpty()) {
        clear();
        return;
    }
    if (!buffer.isCreated()) {
        buffer.create();
        buffer.setUsagePattern(QOpenGLBuffer::StaticDraw);
    }
    buffer.bind();
    buffer.allocate(vertices.constData(), static_cast<int>(vertices.size() * sizeof(TerrainVertex)));
    buffer.release();
    vertexCount = vertices.size();
    dirty = false;
}

void TerrainMeshVBO::draw(QOpenGLShaderProgram* shader, const QMatrix4x4& mvp,
                          const QVector3D& lightDir, const QVector3D& lightColor, float ambient,
                          QOpenGLTexture* tex) {
    if (vertexCount <= 0 || !buffer.isCreated() || !shader) return;
    shader->bind();
    shader->setUniformValue("u_mvp", mvp);
    shader->setUniformValue("u_lightDir", lightDir);
    shader->setUniformValue("u_lightColor", lightColor);
    shader->setUniformValue("u_ambient", ambient);

    const bool hasTex = (tex && tex->isCreated());
    shader->setUniformValue("u_useTexture", hasTex);
    shader->setUniformValue("u_diffuse", 0);
    if (hasTex) {
        tex->bind(0);
    }

    buffer.bind();
    const int stride = static_cast<int>(sizeof(TerrainVertex));
    shader->enableAttributeArray(0);
    shader->setAttributeBuffer(0, GL_FLOAT, offsetof(TerrainVertex, position), 3, stride);
    shader->enableAttributeArray(1);
    shader->setAttributeBuffer(1, GL_FLOAT, offsetof(TerrainVertex, normal), 3, stride);
    shader->enableAttributeArray(2);
    shader->setAttributeBuffer(2, GL_FLOAT, offsetof(TerrainVertex, texCoord), 2, stride);
    shader->enableAttributeArray(3);
    shader->setAttributeBuffer(3, GL_FLOAT, offsetof(TerrainVertex, color), 3, stride);

    glDrawArrays(GL_TRIANGLES, 0, vertexCount);

    shader->disableAttributeArray(0);
    shader->disableAttributeArray(1);
    shader->disableAttributeArray(2);
    shader->disableAttributeArray(3);
    buffer.release();
    if (hasTex) {
        tex->release(0);
    }
    shader->release();
}

void TerrainMeshVBO::clear() {
    if (buffer.isCreated()) buffer.destroy();
    vertexCount = 0;
    dirty = true;
}


QImage NifViewportWidget::loadTextureImage(const QString& path)
{
    QImage img(path);
    if (!img.isNull()) return img;
    img = loadTga(path);
    if (!img.isNull()) return img;
    img = DdsDecoder::decodeFile(path);
    return img;
}

struct CellModelSubShape {
    int indexStart = 0;
    int indexCount = 0;
    QVector3D baseColor{0.8f, 0.8f, 0.8f};
    QVector3D specularColor{0.2f, 0.2f, 0.2f};
    QVector3D emissionColor{0.0f, 0.0f, 0.0f};
    float specularExponent = 32.0f;
    float opacity = 1.0f;
    QString texturePath;
    QString materialPath;
    QOpenGLTexture* texture = nullptr;
    QOpenGLTexture* alphaTexture = nullptr;  // slot-2 mask, alpha-cutout decals
};

struct CellModel {
    QVector<QVector3D> vertices;
    QVector<QVector3D> normals;
    QVector<QVector2D> uvs;
    QVector<quint32> indices;
    QVector<CellModelSubShape> shapes;
    QVector3D boundsMin;
    QVector3D boundsMax;
    QVector3D centerOffset;
    QVector3D extents;
    QOpenGLBuffer vbo{QOpenGLBuffer::VertexBuffer};
    QOpenGLBuffer ibo{QOpenGLBuffer::IndexBuffer};
    bool gpuReady = false;
    bool loaded = false;
    bool failed = false;
    QString nifDir;

    void cleanup() {
        if (vbo.isCreated()) vbo.destroy();
        if (ibo.isCreated()) ibo.destroy();
        for (auto& s : shapes) {
            if (s.texture) {
                delete s.texture;
                s.texture = nullptr;
            }
            if (s.alphaTexture) {
                delete s.alphaTexture;
                s.alphaTexture = nullptr;
            }
        }
        shapes.clear();
        vertices.clear();
        normals.clear();
        uvs.clear();
        indices.clear();
        gpuReady = false;
    }
};


static void extractNodeGeometry(Nif::Node* node, const QMatrix4x4& parentTransform,
                                CellModel& model)
{
    if (!node) return;

    QMatrix4x4 localTransform = node->transform.localMatrix();

    QMatrix4x4 cumulativeTransform = parentTransform * localTransform;

    for (int si = 0; si < node->shapes.size(); ++si) {
        auto& shape = node->shapes[si];
        const int indexStart = model.indices.size();
        const unsigned int vertexOffset = static_cast<unsigned int>(model.vertices.size());

        if (shape.normals.isEmpty()) {
            shape.recalculateNormals();
        }

        // Shape-local TRS on top of the node chain. Positions use `map()`
        // (translation matters) and normals use `mapVector()` (it does not).
        const QMatrix4x4 shapeTransform =
            cumulativeTransform * shape.transform.localMatrix();

        for (int vi = 0; vi < shape.vertices.size(); ++vi) {
            const auto& v = shape.vertices[vi];
            model.vertices.append(shapeTransform.map(QVector3D(v.x, v.y, v.z)));

            if (vi < shape.normals.size()) {
                const auto& n = shape.normals[vi];
                model.normals.append(shapeTransform.mapVector(QVector3D(n.x, n.y, n.z)).normalized());
            } else {
                model.normals.append(QVector3D(0.0f, 1.0f, 0.0f));
            }

            if (vi < shape.uvs.size()) {
                model.uvs.append(QVector2D(shape.uvs[vi].u, shape.uvs[vi].v));
            } else {
                model.uvs.append(QVector2D(0.0f, 0.0f));
            }
        }

        if (!shape.indices.isEmpty()) {
            for (unsigned int idx : shape.indices) {
                model.indices.append(vertexOffset + idx);
            }
        } else {
            for (unsigned int i = 0; i + 2 < shape.vertices.size(); i += 3) {
                model.indices.append(vertexOffset + i);
                model.indices.append(vertexOffset + i + 1);
                model.indices.append(vertexOffset + i + 2);
            }
        }

        CellModelSubShape sub;
        sub.indexStart = indexStart;
        sub.indexCount = model.indices.size() - indexStart;
        sub.baseColor = QVector3D(qBound(0.0f, shape.baseColor.r, 1.0f),
                                  qBound(0.0f, shape.baseColor.g, 1.0f),
                                  qBound(0.0f, shape.baseColor.b, 1.0f));
        sub.specularColor = QVector3D(shape.specularColor.r, shape.specularColor.g, shape.specularColor.b);
        sub.emissionColor = QVector3D(shape.emissionColor.r, shape.emissionColor.g, shape.emissionColor.b);
        sub.opacity = shape.baseColor.a;
        sub.texturePath = shape.texture;
        sub.materialPath = shape.materialPath;
        model.shapes.append(sub);
    }

    for (Nif::Node* child : node->children) {
        extractNodeGeometry(child, cumulativeTransform, model);
    }
}

void NifViewportWidget::setDataDir(const QString& dir)
{
    if (mDataDir != dir) {
        mDataDir = dir;
        m_flushCellModels = true;   // destroyed while current in paintGlScene
        m_cellRefVBO.dirty = true;
        m_cellRefSolidVBO.dirty = true;
        if (glWidget) glWidget->update();
    }
}

void NifViewportWidget::flushCellModelCache()
{
    for (auto it = m_cellModelCache.begin(); it != m_cellModelCache.end(); ++it) {
        if (CellModel* m = it.value()) {
            m->cleanup();
            delete m;
        }
    }
    m_cellModelCache.clear();
}

bool NifViewportWidget::uploadCellModelGpu(CellModel& model, const QString& nifDir)
{
    if (model.vertices.isEmpty() || model.indices.isEmpty())
        return false;
    if (model.gpuReady)
        return true;

    // Interleaved layout: Pos(3) + Normal(3) + TexCoord(2) + Color(4) = 12 floats (48 bytes)
    QVector<float> interleaved;
    interleaved.reserve(model.vertices.size() * 12);
    for (int i = 0; i < model.vertices.size(); ++i) {
        interleaved.append(model.vertices[i].x());
        interleaved.append(model.vertices[i].y());
        interleaved.append(model.vertices[i].z());
        interleaved.append(model.normals[i].x());
        interleaved.append(model.normals[i].y());
        interleaved.append(model.normals[i].z());
        interleaved.append(model.uvs[i].x());
        interleaved.append(model.uvs[i].y());
        interleaved.append(1.0f);
        interleaved.append(1.0f);
        interleaved.append(1.0f);
        interleaved.append(1.0f);
    }

    bool buffersOk = model.vbo.create();
    if (buffersOk) buffersOk = model.vbo.bind();
    if (buffersOk) {
        model.vbo.allocate(interleaved.constData(), interleaved.size() * sizeof(float));
        model.vbo.release();
    }
    if (!buffersOk) {
        // Failed upload stays retryable: no gpuReady mark, CPU geometry intact.
        model.vbo.destroy();
        return false;
    }

    if (buffersOk) buffersOk = model.ibo.create();
    if (buffersOk) buffersOk = model.ibo.bind();
    if (buffersOk) {
        model.ibo.allocate(model.indices.constData(), model.indices.size() * sizeof(quint32));
        model.ibo.release();
    }
    if (!buffersOk) {
        model.ibo.destroy();
        return false;
    }

    auto resolveTextureFile = [&](const QString& rel) -> QString {
        return resolveNifTexture(rel, mDataDir, nifDir);
    };

    bool texOk = true;
    for (auto& shape : model.shapes) {
        // Fallout 4 names a .bgsm/.bgem material rather than a texture; the
        // diffuse map is only recorded in that file's slots. Starfield's .mat
        // graph is a different format and keeps its own path below.
        const bool bgsmMaterial =
            shape.materialPath.endsWith(QLatin1String(".bgsm"), Qt::CaseInsensitive)
            || shape.materialPath.endsWith(QLatin1String(".bgem"), Qt::CaseInsensitive);
        if (bgsmMaterial && shape.texturePath.isEmpty() && !mDataDir.isEmpty()) {
            BgsmFile::Textures tex;
            const QString matPath = AssetResolver::resolveOrExtract(
                BgsmFile::normalizeMaterialPath(shape.materialPath), mDataDir);
            if (!matPath.isEmpty() && BgsmFile::read(matPath, tex))
                shape.texturePath = tex.diffuse;
        }

        // Starfield NIFs name a .mat instead of a texture or a colour. Its
        // layer graph gives the albedo map and a tint; a painted material has
        // only the tint, so the shape still gets its paint colour.
        if (!shape.materialPath.isEmpty() && !bgsmMaterial) {
            if (shape.texturePath.isEmpty())
                shape.texturePath = MatFile::colorTexture(shape.materialPath, mDataDir);
            const QColor tint = MatFile::baseTint(shape.materialPath, mDataDir);
            if (tint.isValid())
                shape.baseColor = QVector3D(float(tint.redF()), float(tint.greenF()), float(tint.blueF()));
        }

        if (!shape.texturePath.isEmpty() && !shape.texture) {
            if (const QString resolvedTex = resolveTextureFile(shape.texturePath);
                !resolvedTex.isEmpty() && QFileInfo::exists(resolvedTex))
            {
                QImage img = loadTextureImage(resolvedTex);
                if (!img.isNull()) {
                    shape.texture = new QOpenGLTexture(img);
                    applyFilterToTexture(*shape.texture);
                    if (!shape.texture->isCreated()) {
                        delete shape.texture;
                        shape.texture = nullptr;
                        texOk = false;   // retry the whole upload next paint
                    }
                }
            }
        }

        // An alpha cutout mask is what an alpha-only decal is made of; it is
        // only ever read by the alpha-test discard, never as colour.
        if (!shape.alphaTexture && !shape.materialPath.isEmpty()) {
            if (const QString mask = MatFile::opacityTexture(shape.materialPath, mDataDir);
                !mask.isEmpty())
            {
                if (const QString resolvedMask = resolveTextureFile(mask);
                    !resolvedMask.isEmpty() && QFileInfo::exists(resolvedMask))
                {
                    QImage img = loadTextureImage(resolvedMask);
                    if (!img.isNull()) {
                        shape.alphaTexture = new QOpenGLTexture(img);
                        applyFilterToTexture(*shape.alphaTexture);
                        if (!shape.alphaTexture->isCreated()) {
                            delete shape.alphaTexture;
                            shape.alphaTexture = nullptr;
                            texOk = false;
                        }
                    }
                }
            }
        }
    }

    model.gpuReady = texOk;   // every required buffer and texture exists here
    return model.gpuReady;
}

CellModel* NifViewportWidget::getOrLoadCellModel(const QString& modelPath)
{
    if (modelPath.isEmpty())
        return nullptr;

    QString norm = modelPath;
    norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (norm.startsWith(QLatin1Char('/')))
        norm.remove(0, 1);

    auto it = m_cellModelCache.find(norm);
    if (it != m_cellModelCache.end())
        return it.value()->failed ? nullptr : it.value();

    // The cache owns the model from here on, including the failure paths below:
    // a unique_ptr here freed the object while m_cellModelCache kept the
    // pointer, so the next paint dereferenced freed memory.
    CellModel* model = new CellModel;
    m_cellModelCache.insert(norm, model);

    QString resolved;
    if (QFileInfo::exists(norm)) {
        resolved = norm;
    } else {
        resolved = AssetResolver::resolveOrExtract(norm, mDataDir);
        if (resolved.isEmpty() && !norm.startsWith("meshes/", Qt::CaseInsensitive)) {
            resolved = AssetResolver::resolveOrExtract(QStringLiteral("meshes/") + norm, mDataDir);
        }
    }

    if (resolved.isEmpty() || !QFileInfo::exists(resolved)) {
        model->failed = true;
        return nullptr;
    }

    Nif::NifParser parser;
    if (!parser.load(resolved)) {
        model->failed = true;
        return nullptr;
    }

    Nif::Node* root = parser.getRoot();
    if (!root) {
        model->failed = true;
        return nullptr;
    }

    QMatrix4x4 identity;
    extractNodeGeometry(root, identity, *model);

    model->loaded = !model->vertices.isEmpty() && !model->indices.isEmpty();
    if (!model->loaded) {
        model->failed = true;
        return nullptr;
    }

    if (!model->vertices.isEmpty()) {
        QVector3D bmin( 1e9f,  1e9f,  1e9f);
        QVector3D bmax(-1e9f, -1e9f, -1e9f);
        for (const auto& v : model->vertices) {
            if (!std::isfinite(v.x()) || !std::isfinite(v.y()) || !std::isfinite(v.z()))
                continue;
            if (std::abs(v.x()) > 100000.f || std::abs(v.y()) > 100000.f || std::abs(v.z()) > 100000.f)
                continue;
            bmin.setX(std::min(bmin.x(), v.x()));
            bmin.setY(std::min(bmin.y(), v.y()));
            bmin.setZ(std::min(bmin.z(), v.z()));
            bmax.setX(std::max(bmax.x(), v.x()));
            bmax.setY(std::max(bmax.y(), v.y()));
            bmax.setZ(std::max(bmax.z(), v.z()));
        }
        if (bmin.x() <= bmax.x()) {
            model->boundsMin = bmin;
            model->boundsMax = bmax;
            model->centerOffset = (bmin + bmax) * 0.5f;
            model->extents = (bmax - bmin) * 0.5f;
        } else {
            model->boundsMin = QVector3D(-32.f, -32.f, -32.f);
            model->boundsMax = QVector3D(32.f, 32.f, 32.f);
            model->centerOffset = QVector3D(0.f, 0.f, 0.f);
            model->extents = QVector3D(32.f, 32.f, 32.f);
        }
    }
    model->nifDir = QFileInfo(resolved).absolutePath();
    // No GPU work here: paintGlScene uploads loaded models while its context is
    // current, so the caller only sees CPU state plus bounds.
    return model;
}

// Child viewport owning the three GL entry points: Qt makes the widget's
// context current only inside initializeGL/resizeGL/paintGL, so buffers must be
// created and drawn there (the parent's paintEvent had no such guarantee).
class ViewportGL : public QOpenGLWidget
{
public:
    explicit ViewportGL(NifViewportWidget* owner)
        : QOpenGLWidget(owner), m_owner(owner) {}

protected:
    void initializeGL() override { m_owner->setupOpenGL(); }
    void resizeGL(int, int) override { m_owner->updateCamera(); }
    void paintGL() override { m_owner->paintGlScene(); }

    // Teardown runs while the child's framebuffer (and therefore its context) is
    // still alive, so cached buffers are destroyed while current. shortcut: if a
    // future Qt revision tears the FBO down before this point, move cleanup into
    // a pre-destruction hook instead.
    ~ViewportGL() {
        if (m_owner->m_cellModelCache.isEmpty())
            return;
        auto* child = static_cast<QOpenGLWidget*>(this);
        // makeCurrent()/doneCurrent() pair: Qt 6 gives no success flag, and the
        // object is still fully alive inside this body.
        child->makeCurrent();
        m_owner->flushCellModelCache();
        child->doneCurrent();
    }

private:
    NifViewportWidget* m_owner;
};

NifViewportWidget::NifViewportWidget(QWidget* parent) :
    QWidget(parent),
    glWidget(nullptr),
    shaderProgram(nullptr),
    vbo(QOpenGLBuffer::VertexBuffer),
    ibo(QOpenGLBuffer::IndexBuffer),
    meshBuilt(false),
    rotationX(-60.0f),
    rotationY(-45.0f),
    zoom(1.0f),
    cameraPos(0.0f, 0.0f, 0.0f),
    dragging(false),
    selectedShape(-1),
    highlightEnabled(true),
    hierarchyVisible(false),
    selectedNode(nullptr),
    animState(nullptr),
    nifAnimData(nullptr),
    animTimeline(nullptr),
    animTimeLabel(nullptr),
    animClipLabel(nullptr),
    animSpeedCombo(nullptr),
    animClipCombo(nullptr),
    animPlayBtn(nullptr),
    animStopBtn(nullptr),
    animLoopBtn(nullptr),
    animToolbar(nullptr),
    animDraggingSlider(false)
{
    setMinimumSize(400, 300);
    setMouseTracking(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QToolBar(this);
    m_viewportBar = toolbar;
    toolbar->setIconSize(QSize(15, 15));
    toolbar->setMovable(false);

    // Keep edit-mode & snap actions alive for internal keybinding / master toolbar sync
    mEditModeGroup = new QActionGroup(this);
    mEditModeGroup->setExclusive(true);
    mActionSelect = mEditModeGroup->addAction(tr("Select"));
    mActionMove = mEditModeGroup->addAction(tr("Move"));
    mActionRotate = mEditModeGroup->addAction(tr("Rotate"));
    mActionScale = mEditModeGroup->addAction(tr("Scale"));
    mActionSelect->setCheckable(true);
    mActionMove->setCheckable(true);
    mActionRotate->setCheckable(true);
    mActionScale->setCheckable(true);
    mActionSelect->setChecked(true);
    connect(mEditModeGroup, &QActionGroup::triggered, this, [this](QAction* a) {
        if (a == mActionSelect) setEditMode(EditMode::Select);
        else if (a == mActionMove) setEditMode(EditMode::Move);
        else if (a == mActionRotate) setEditMode(EditMode::Rotate);
        else if (a == mActionScale) setEditMode(EditMode::Scale);
    });

    // 1. Compact Snap popover (grid + angle toggles & spinboxes)
    auto* snapBtn = new QToolButton(toolbar);
    snapBtn->setText(tr("Snap"));
    snapBtn->setIcon(openck::IconHelper::icon(QStringLiteral("snap-grid")));
    snapBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    snapBtn->setPopupMode(QToolButton::InstantPopup);
    auto* snapMenu = new QMenu(snapBtn);

    mActionSnapGrid = snapMenu->addAction(tr("Snap to Grid"));
    mActionSnapGrid->setCheckable(true);
    connect(mActionSnapGrid, &QAction::toggled, this, [this](bool on) {
        mSnapToGrid = on;
        updateHintOverlay();
    });

    mActionSnapAngle = snapMenu->addAction(tr("Snap to Angle"));
    mActionSnapAngle->setCheckable(true);
    connect(mActionSnapAngle, &QAction::toggled, this, [this](bool on) {
        mSnapToAngle = on;
        updateHintOverlay();
    });

    snapMenu->addSeparator();
    auto* snapWidget = new QWidget(snapMenu);
    auto* snapForm = new QFormLayout(snapWidget);
    snapForm->setContentsMargins(8, 4, 8, 6);
    mSnapGridSpin = new QDoubleSpinBox(snapWidget);
    mSnapGridSpin->setRange(0.01, 4096.0);
    mSnapGridSpin->setDecimals(3);
    mSnapGridSpin->setValue(mSnapGridSize);
    connect(mSnapGridSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
        [this](double v) { mSnapGridSize = v; });
    snapForm->addRow(tr("Grid Step:"), mSnapGridSpin);

    mSnapAngleSpin = new QSpinBox(snapWidget);
    mSnapAngleSpin->setRange(1, 180);
    mSnapAngleSpin->setValue(mSnapAngleIncrement);
    mSnapAngleSpin->setSuffix(QStringLiteral("\u00b0"));
    connect(mSnapAngleSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
        [this](int v) {
            mSnapAngleIncrement = v;
            mSnapAngleDegrees = static_cast<float>(v);
        });
    snapForm->addRow(tr("Angle Step:"), mSnapAngleSpin);

    auto* snapWidgetAct = new QWidgetAction(snapMenu);
    snapWidgetAct->setDefaultWidget(snapWidget);
    snapMenu->addAction(snapWidgetAct);
    snapBtn->setMenu(snapMenu);
    m_snapMenuAction = toolbar->addWidget(snapBtn);

    // 2. Compact Overlays & Shading popover (replaces 10 separate buttons)
    auto* overlaysBtn = new QToolButton(toolbar);
    overlaysBtn->setText(tr("Overlays"));
    overlaysBtn->setIcon(openck::IconHelper::icon(QStringLiteral("grid")));
    overlaysBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    overlaysBtn->setPopupMode(QToolButton::InstantPopup);
    auto* overlaysMenu = new QMenu(overlaysBtn);

    auto addOverlayToggle = [overlaysMenu](const QString& label, bool initial, std::function<void(bool)> fn) {
        QAction* act = overlaysMenu->addAction(label);
        act->setCheckable(true);
        act->setChecked(initial);
        QObject::connect(act, &QAction::toggled, fn);
        return act;
    };
    addOverlayToggle(tr("Wireframe"), false, [this](bool on) { setWireframeMode(on); });
    QAction* gridAct = addOverlayToggle(tr("Ground Grid"), false, [this](bool on) { setGridEnabled(on); });
    gridAct->setObjectName(QStringLiteral("gridAction"));
    addOverlayToggle(tr("Cell Grid"), false, [this](bool on) { cellGridEnabled = on; if (glWidget) glWidget->update(); });
    addOverlayToggle(tr("Axis"), false, [this](bool on) { axisEnabled = on; if (glWidget) glWidget->update(); });
    addOverlayToggle(tr("Bounds"), false, [this](bool on) { setBoundsEnabled(on); });
    addOverlayToggle(tr("Collision"), false, [this](bool on) { setCollisionEnabled(on); });
    overlaysMenu->addSeparator();
    addOverlayToggle(tr("GPU Skinning"), gpuSkinning, [this](bool on) { setGpuSkinningEnabled(on); });

    auto* filterWidget = new QWidget(overlaysMenu);
    auto* filterRow = new QHBoxLayout(filterWidget);
    filterRow->setContentsMargins(8, 4, 8, 6);
    filterRow->addWidget(new QLabel(tr("Texture:"), filterWidget));
    auto* filterCombo = new QComboBox(filterWidget);
    filterCombo->setObjectName("filterCombo");
    filterCombo->addItems({tr("Linear"), tr("Nearest"), tr("Mipmap")});
    connect(filterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &NifViewportWidget::onFilterChanged);
    filterRow->addWidget(filterCombo);
    auto* filterAct = new QWidgetAction(overlaysMenu);
    filterAct->setDefaultWidget(filterWidget);
    overlaysMenu->addAction(filterAct);
    overlaysBtn->setMenu(overlaysMenu);
    toolbar->addWidget(overlaysBtn);

    // 3. Sun / Lighting compact group
    auto* todCombo = new QComboBox(toolbar);
    todCombo->setObjectName("todCombo");
    todCombo->addItems({tr("Day"), tr("Dawn"), tr("Dusk"), tr("Night")});
    todCombo->setCurrentIndex(0);
    todCombo->setToolTip(tr("Time of Day lighting preset"));
    toolbar->addWidget(todCombo);
    connect(todCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        setTimeOfDay(static_cast<TimeOfDay>(idx));
    });

    auto* defaultLightBtn = new QToolButton(toolbar);
    defaultLightBtn->setText(tr("Light (A)"));
    defaultLightBtn->setIcon(openck::IconHelper::icon(QStringLiteral("light")));
    defaultLightBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    defaultLightBtn->setCheckable(true);
    defaultLightBtn->setChecked(mDefaultLighting);
    defaultLightBtn->setObjectName("defaultLightBtn");
    defaultLightBtn->setToolTip(tr("Toggle Creation Kit bright default lighting"));
    toolbar->addWidget(defaultLightBtn);
    connect(defaultLightBtn, &QToolButton::toggled, this, &NifViewportWidget::setDefaultLightingEnabled);

    // 4. Camera preset dropdown
    m_cameraPresetCombo = new QComboBox(toolbar);
    m_cameraPresetCombo->setObjectName("cameraPresetCombo");
    m_cameraPresetCombo->addItems({tr("Front"), tr("Top"), tr("Side"), tr("Isometric"), tr("Reset")});
    m_cameraPresetCombo->setToolTip(tr("Camera view preset"));
    toolbar->addWidget(m_cameraPresetCombo);
    connect(m_cameraPresetCombo, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) {
        switch (index) {
        case 0: rotationX = 0.0f; rotationY = 0.0f; zoom = 1.0f; break;
        case 1: rotationX = 90.0f; rotationY = 0.0f; zoom = 1.0f; break;
        case 2: rotationX = 0.0f; rotationY = 90.0f; zoom = 1.0f; break;
        case 3: rotationX = 45.0f; rotationY = 45.0f; zoom = 1.0f; break;
        case 4: rotationX = 0.0f; rotationY = 0.0f; zoom = 1.0f; cameraPos = QVector3D(0, 0, 0); break;
        default: return;
        }
        updateCamera();
    });

    // 5. Compact Mesh & Hierarchy popover
    auto* meshBtn = new QToolButton(toolbar);
    meshBtn->setText(tr("Mesh"));
    meshBtn->setPopupMode(QToolButton::InstantPopup);
    auto* meshMenu = new QMenu(meshBtn);

    QAction* hierarchyAct = meshMenu->addAction(tr("Toggle Node Hierarchy"));
    hierarchyAct->setCheckable(true);
    connect(hierarchyAct, &QAction::toggled, this, &NifViewportWidget::toggleHierarchy);

    QAction* editAction = meshMenu->addAction(tr("Edit Mesh..."));
    connect(editAction, &QAction::triggered, this, [this]() {
        if (!nifParser) {
            LOG_ERROR("No NIF loaded to edit");
            return;
        }
        MeshEditorDialog dialog(nifParser.get(), this, this);
        dialog.exec();
    });

    QAction* exportAction = meshMenu->addAction(tr("Export NIF..."));
    connect(exportAction, &QAction::triggered, this, &NifViewportWidget::exportNif);

    meshMenu->addSeparator();
    auto* shapeWidget = new QWidget(meshMenu);
    auto* shapeRow = new QHBoxLayout(shapeWidget);
    shapeRow->setContentsMargins(8, 4, 8, 6);
    shapeRow->addWidget(new QLabel(tr("Shape:"), shapeWidget));
    m_shapePickerCombo = new QComboBox(shapeWidget);
    m_shapePickerCombo->setObjectName("shapePickerCombo");
    m_shapePickerCombo->setMinimumWidth(140);
    connect(m_shapePickerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
        if (index < 0) return;
        setSelectedShapeByName(m_shapePickerCombo->itemText(index));
    });
    shapeRow->addWidget(m_shapePickerCombo);
    auto* shapeAct = new QWidgetAction(meshMenu);
    shapeAct->setDefaultWidget(shapeWidget);
    meshMenu->addAction(shapeAct);
    meshBtn->setMenu(meshMenu);
    m_meshMenuAction = toolbar->addWidget(meshBtn);

    // M53 authoring toolbar controls: Jolt Run Sim / Reset Sim and Room Bound fit.
    auto* runSimBtn = new QToolButton(toolbar);
    runSimBtn->setObjectName(QStringLiteral("viewportRunSimBtn"));
    runSimBtn->setText(tr("Run Sim"));
    runSimBtn->setToolTip(tr("Drop and settle placed cell references using Jolt Physics"));
    auto* resetSimBtn = new QToolButton(toolbar);
    resetSimBtn->setObjectName(QStringLiteral("viewportResetSimBtn"));
    resetSimBtn->setText(tr("Reset Sim"));
    resetSimBtn->setToolTip(tr("Restore cell references to the pre-simulation snapshot"));
    resetSimBtn->setEnabled(false);
    auto* roomBoundBtn = new QToolButton(toolbar);
    roomBoundBtn->setObjectName(QStringLiteral("viewportRoomBoundBtn"));
    roomBoundBtn->setText(tr("Room Bound"));
    roomBoundBtn->setToolTip(tr("Fit a Room Bound AABB around current cell references"));

    auto viewportSim = std::make_shared<ViewportSim>();
    connect(runSimBtn, &QToolButton::clicked, this, [this, viewportSim, resetSimBtn]() {
        if (cellReferences.isEmpty())
        {
            if (m_coordLabel)
                m_coordLabel->setText(tr("Run Sim: no cell references"));
            return;
        }
        QVector<SimBody> bodies;
        bodies.reserve(cellReferences.size());
        for (int i = 0; i < cellReferences.size(); ++i)
        {
            SimBody b;
            b.refIndex = i;
            b.position = cellReferences[i].position;
            b.halfExtent = 0.5f * qMax(0.1f, cellReferences[i].scale);
            b.halfHeight = 0.5f * qMax(0.1f, cellReferences[i].scale);
            bodies.append(b);
        }
        viewportSim->captureSnapshot(bodies);
        viewportSim->runToSettle(240, 1.0f / 60.0f, 0.0f, -9.81f);
        QVector<ViewportCellRef> updated = cellReferences;
        for (const SimBody& b : viewportSim->bodies())
        {
            if (b.refIndex >= 0 && b.refIndex < updated.size())
                updated[b.refIndex].position = b.position;
        }
        setCellReferences(updated);
        resetSimBtn->setEnabled(true);
        if (m_coordLabel)
            m_coordLabel->setText(viewportSim->usesJoltPhysics()
                ? tr("Jolt Sim: settled %1 ref(s)").arg(bodies.size())
                : tr("Sim: settled %1 ref(s)").arg(bodies.size()));
    });
    connect(resetSimBtn, &QToolButton::clicked, this, [this, viewportSim, resetSimBtn]() {
        viewportSim->resetToSnapshot();
        QVector<ViewportCellRef> updated = cellReferences;
        for (const SimBody& b : viewportSim->bodies())
        {
            if (b.refIndex >= 0 && b.refIndex < updated.size())
                updated[b.refIndex].position = b.position;
        }
        setCellReferences(updated);
        resetSimBtn->setEnabled(false);
        if (m_coordLabel)
            m_coordLabel->setText(tr("Sim reset to snapshot"));
    });
    connect(roomBoundBtn, &QToolButton::clicked, this, [this]() {
        QVector<QVector3D> pts;
        pts.reserve(cellReferences.size());
        for (const auto& r : cellReferences)
            pts.append(r.position);
        const RoomBoundBox box = RoomBoundTool::fitAroundPoints(pts, 32.0f);
        if (m_coordLabel)
            m_coordLabel->setText(tr("RoomBound c=(%1,%2,%3) h=(%4,%5,%6)")
                .arg(box.center.x(), 0, 'f', 1)
                .arg(box.center.y(), 0, 'f', 1)
                .arg(box.center.z(), 0, 'f', 1)
                .arg(box.halfExtents.x(), 0, 'f', 1)
                .arg(box.halfExtents.y(), 0, 'f', 1)
                .arg(box.halfExtents.z(), 0, 'f', 1));
    });
    toolbar->addWidget(runSimBtn);
    toolbar->addWidget(resetSimBtn);
    toolbar->addWidget(roomBoundBtn);

    // Right-aligned coordinate readout
    auto* spacer = new QWidget(toolbar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);

    m_coordLabel = new QLabel(toolbar);
    m_coordLabel->setObjectName("coordLabel");
    m_coordLabel->setProperty("role", "muted");
    m_coordLabel->setToolTip(tr("Camera and selected reference position (game units)"));
    toolbar->addWidget(m_coordLabel);
    updateCoordinateReadout();

    layout->addWidget(toolbar);

    animState = new NifAnimationState(this);
    setupAnimToolbar();
    setupParticleToolbar();

    mainSplitter = new QSplitter(Qt::Horizontal, this);

    setAcceptDrops(true);
    glWidget = new ViewportGL(this);
    glWidget->setAcceptDrops(true);
    glWidget->setMouseTracking(true);
    glWidget->setFocusPolicy(Qt::StrongFocus);
    glWidget->installEventFilter(this);

    m_emptyHintLabel = new QLabel(
        tr("<b>Render Window</b><br><br>"
           "Click a record in <b>Object Window</b> to preview in 3D, or double-click a Cell in <b>Cell View</b>.<br>"
           "<span style='color:#aeb6c4;'>Left-Drag: Orbit &nbsp;|&nbsp; Wheel: Zoom &nbsp;|&nbsp; Right-Drag + WASD: Fly</span>"),
        this);
    m_emptyHintLabel->setAlignment(Qt::AlignCenter);
    m_emptyHintLabel->setWordWrap(true);
    m_emptyHintLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_emptyHintLabel->setStyleSheet(QStringLiteral("color: rgba(224, 230, 238, 220); background: transparent; padding: 24px;"));

    m_hintOverlayLabel = new QLabel(this);
    m_hintOverlayLabel->setObjectName(QStringLiteral("viewportHintOverlay"));
    m_hintOverlayLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_hintOverlayLabel->setStyleSheet(QStringLiteral(
        "QLabel {"
        "  color: rgba(232, 237, 245, 225);"
        "  background-color: rgba(24, 28, 36, 175);"
        "  border: 1px solid rgba(255, 255, 255, 35);"
        "  border-radius: 4px;"
        "  padding: 4px 8px;"
        "  font-size: 11px;"
        "}"));
    m_hintOverlayLabel->setVisible(false);

    mainSplitter->addWidget(glWidget);

    auto* rightPanel = new QWidget();
    auto* rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(4, 4, 4, 4);

    hierarchyTree = new QTreeWidget(rightPanel);
    hierarchyTree->setHeaderLabel(tr("Node Hierarchy"));
    rightLayout->addWidget(hierarchyTree, 1);

    nodeInfoLabel = new QLabel(tr("No node selected"), rightPanel);
    nodeInfoLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    rightLayout->addWidget(nodeInfoLabel);

    m_pivotInfoLabel = new QLabel(tr("No pivot"), rightPanel);
    m_pivotInfoLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    rightLayout->addWidget(m_pivotInfoLabel);

    mainSplitter->addWidget(rightPanel);
    mainSplitter->setSizes({400, 200});
    rightPanel->setVisible(false);

    layout->addWidget(mainSplitter);

    setLayout(layout);

    connect(hierarchyTree, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int column) {
        Q_UNUSED(column);
        if (!item) return;
        quint64 ptr = item->data(0, Qt::UserRole).toULongLong();
        if (ptr == 0) return;
        Nif::Node* node = reinterpret_cast<Nif::Node*>(static_cast<quintptr>(ptr));
        if (selectedNode == node) {
            selectedNode = nullptr;
        } else {
            selectedNode = node;
        }
        updateNodeMetadata();
        glWidget->update();
    });
}

NifViewportWidget::~NifViewportWidget()
{
    if (m_particleSystem) {
        m_particleSystem->stop();
    }

    // The GL objects belong to the widget's context and are reclaimed when Qt
    // destroys it. Releasing them by hand here (or from a close/hide handler)
    // faults intermittently, because the context is already being torn down
    // while Qt still runs the close sequence. The pointers are cleared so a
    // repaint arriving during teardown bails out instead of touching freed
    // state.
    shaderProgram = nullptr;
    m_overlayShader = nullptr;
    m_particleRenderer = nullptr;

    delete glWidget;
    glWidget = nullptr;
    delete animState;
    delete nifAnimData;
    delete m_particleSystem;
    m_particleSystem = nullptr;
}

bool NifViewportWidget::loadNif(const QString& fileName)
{
    LOG_INFO(QString("Loading NIF: %1").arg(fileName));

    nifParser.reset(new Nif::NifParser());
    mLastLoadError.clear();
    if (!nifParser->load(fileName)) {
        mLastLoadError = nifParser->lastError();
        if (mLastLoadError.isEmpty())
            mLastLoadError = QStringLiteral("unknown");
        LOG_ERROR(QString("Failed to load NIF %1: %2").arg(fileName, mLastLoadError));
        // Nothing was drawn, so nothing is left pointing at a dead parser.
        nifParser.reset();
        return false;
    }

    currentNifFile = fileName;
    nifFileDir = QFileInfo(fileName).absolutePath();
    LOG_INFO("NIF loaded successfully");
    clearPreviewPrimitive();
    buildMesh();
    buildHierarchyTree();
    initAnimationState();
    initParticleSystems();
    resetViewToObject();
    glWidget->update();
    return true;
}

bool NifViewportWidget::loadCompositeNif(const QStringList& fileNames)
{
    if (fileNames.isEmpty())
        return false;
    if (fileNames.size() == 1)
        return loadNif(fileNames.first());

    const QString primary = fileNames.first();
    LOG_INFO(QString("Loading composite NIF (%1 parts): %2").arg(fileNames.size()).arg(primary));

    nifParser.reset(new Nif::NifParser());
    mLastLoadError.clear();
    if (!nifParser->load(primary)) {
        mLastLoadError = nifParser->lastError();
        if (mLastLoadError.isEmpty())
            mLastLoadError = QStringLiteral("unknown");
        LOG_ERROR(QString("Failed to load primary NIF %1: %2").arg(primary, mLastLoadError));
        nifParser.reset();
        return false;
    }

    for (int i = 1; i < fileNames.size(); ++i)
        nifParser->attachCompositeNif(fileNames[i]);

    currentNifFile = primary;
    nifFileDir = QFileInfo(primary).absolutePath();
    clearPreviewPrimitive();
    buildMesh();
    buildHierarchyTree();
    initAnimationState();
    initParticleSystems();
    resetViewToObject();
    glWidget->update();
    return true;
}

bool NifViewportWidget::saveNif(const QString& fileName)
{
    if (!nifParser) {
        LOG_ERROR("No NIF loaded to save");
        return false;
    }
    if (QFileInfo::exists(fileName))
        AssetVersionStore::captureSnapshot(fileName, QStringLiteral("Pre-Save Backup"));
    const bool ok = nifParser->save(fileName);
    if (ok) {
        currentNifFile = fileName;
        AssetVersionStore::captureSnapshot(fileName, QStringLiteral("OpenCK Mesh Save"));
    }
    return ok;
}

void NifViewportWidget::exportNif()
{
    if (!nifParser) {
        LOG_ERROR("No NIF loaded to export");
        return;
    }

    QString suggested = currentNifFile;
    if (suggested.isEmpty()) {
        suggested = "exported.nif";
    } else {
        QFileInfo info(suggested);
        suggested = info.absolutePath() + "/" + info.baseName() + "_export.nif";
    }

    QString fileName = QFileDialog::getSaveFileName(this,
        tr("Export NIF"), suggested, tr("NIF Files (*.nif)"));
    if (fileName.isEmpty()) {
        return;
    }

    if (saveNif(fileName)) {
        LOG_INFO(QString("NIF exported to: %1").arg(fileName));
    } else {
        LOG_ERROR("NIF export failed");
    }
}

void NifViewportWidget::translateMesh(float dx, float dy, float dz)
{
    if (!nifParser) return;
    nifParser->translateAll(dx, dy, dz);
    buildMesh();
    glWidget->update();
}

void NifViewportWidget::scaleMesh(float factor)
{
    if (!nifParser) return;
    nifParser->scaleAll(factor);
    buildMesh();
    glWidget->update();
}

int NifViewportWidget::vertexCount() const
{
    if (m_primitiveVBO.vertexCount > 0)
        return m_primitiveVBO.vertexCount;
    if (!m_primitiveVBO.pending.isEmpty())
        return m_primitiveVBO.pending.size();
    return nifParser ? nifParser->totalVertexCount() : 0;
}

int NifViewportWidget::triangleCount() const
{
    return vertexCount() / 3;
}

void NifViewportWidget::refreshMesh()
{
    if (!nifParser) return;
    buildMesh();
    glWidget->update();
}

void NifViewportWidget::showPreviewPrimitive(PrimitiveMeshGenerator::Type type, float size)
{
    // A primitive stands in for a real model, so it has to be framed the same
    // way: this is what the placeholder looks like when the model will not
    // resolve, and an unframed one is invisible at any zoom.
    const PrimitiveMeshGenerator::Mesh mesh =
        PrimitiveMeshGenerator::generate(type, size);

    m_modelRadius = 0.0f;
    m_modelCentre = QVector3D(0.0f, 0.0f, 0.0f);
    if (!mesh.vertices.isEmpty()) {
        QVector3D lo = mesh.vertices.first(), hi = mesh.vertices.first();
        for (const QVector3D& v : mesh.vertices) {
            lo.setX(qMin(lo.x(), v.x())); lo.setY(qMin(lo.y(), v.y())); lo.setZ(qMin(lo.z(), v.z()));
            hi.setX(qMax(hi.x(), v.x())); hi.setY(qMax(hi.y(), v.y())); hi.setZ(qMax(hi.z(), v.z()));
        }
        m_modelCentre = (lo + hi) * 0.5f;
        m_modelRadius = 0.5f * (hi - lo).length();
    }

    QVector<OverlayVertex> verts;
    verts.reserve(mesh.vertices.size());
    const QVector3D baseColor(0.85f, 0.88f, 0.94f);

    // Compute face normals and light shading so the primitive has clear 3D definition
    for (int i = 0; i + 2 < mesh.vertices.size(); i += 3)
    {
        const QVector3D& v0 = mesh.vertices[i];
        const QVector3D& v1 = mesh.vertices[i + 1];
        const QVector3D& v2 = mesh.vertices[i + 2];
        QVector3D normal = QVector3D::crossProduct(v1 - v0, v2 - v0).normalized();
        float diff = qMax(0.25f, QVector3D::dotProduct(normal, mLightDir.normalized()));
        QVector3D faceColor = baseColor * (0.45f + 0.55f * diff);

        verts.append({ v0, faceColor });
        verts.append({ v1, faceColor });
        verts.append({ v2, faceColor });
    }

    m_primitiveVBO.stage(verts, GL_TRIANGLES);   // built in paintGlScene, where current
    resetViewToObject();
    glWidget->update();
    LOG_INFO(QString("Showing preview primitive (%1 triangles)")
        .arg(mesh.triangleCount()));
}

void NifViewportWidget::resetViewToObject()
{
    cameraPos = QVector3D(0.0f, 0.0f, 0.0f);
    zoom = 1.0f;
    rotationX = 20.0f;
    rotationY = 45.0f;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::zoomToFit()
{
    // The preview camera builds its ortho window from the mesh bounding sphere,
    // so a zoom of 1 with the model centred is the fit. Anything already framed
    // keeps its rotation; only the distance and pan are reset.
    zoom = 1.0f;
    cameraPos = QVector3D(0.0f, 0.0f, 0.0f);
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setTimeOfDay(TimeOfDay tod)
{
    mTimeOfDay = tod;
    switch (tod) {
    case TimeOfDay::Noon:
        mLightDir = QVector3D(0.4f, 1.0f, 0.3f).normalized();
        mLightColor = QVector3D(1.0f, 0.98f, 0.92f);
        mAmbientStrength = 0.65f;
        mSkyColor = QColor(107, 153, 217);
        break;
    case TimeOfDay::Morning:
        mLightDir = QVector3D(-0.8f, 0.4f, 0.3f).normalized();
        mLightColor = QVector3D(1.0f, 0.80f, 0.55f);
        mAmbientStrength = 0.50f;
        mSkyColor = QColor(153, 122, 140);
        break;
    case TimeOfDay::Sunset:
        mLightDir = QVector3D(0.85f, 0.30f, -0.3f).normalized();
        mLightColor = QVector3D(1.0f, 0.60f, 0.35f);
        mAmbientStrength = 0.45f;
        mSkyColor = QColor(140, 89, 115);
        break;
    case TimeOfDay::Night:
        mLightDir = QVector3D(-0.3f, 0.85f, -0.4f).normalized();
        mLightColor = QVector3D(0.45f, 0.55f, 0.80f);
        mAmbientStrength = 0.30f;
        mSkyColor = QColor(20, 26, 46);
        break;
    }
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setDefaultLightingEnabled(bool enabled)
{
    mDefaultLighting = enabled;
    if (enabled) {
        setTimeOfDay(mTimeOfDay);
    }
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setCellLighting(const QVector3D& ambientColor, const QVector3D& dirColor, const QVector3D& dir)
{
    mAmbientStrength = qBound(0.05f, (ambientColor.x() + ambientColor.y() + ambientColor.z()) / 3.0f, 1.0f);
    mLightColor = dirColor;
    if (dir.lengthSquared() > 0.01f) {
        mLightDir = dir.normalized();
    }
    mDefaultLighting = false;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::clearPreviewPrimitive()
{
    if (m_primitiveVBO.pending.isEmpty() && m_primitiveVBO.vertexCount == 0) return;
    m_primitiveVBO.stage(QVector<OverlayVertex>(), GL_TRIANGLES);   // freed at next paint
    glWidget->update();
}

bool NifViewportWidget::isShowingPreviewPrimitive() const
{
    return !m_primitiveVBO.pending.isEmpty() || m_primitiveVBO.vertexCount > 0;
}

const Nif::NifParser* NifViewportWidget::getNifParser() const
{
    return nifParser.get();
}

void NifViewportWidget::setNavmeshData(const QVector<QVector3D>& triangles)
{
    navmeshTriangles = triangles;
    navmeshEnabled = !triangles.isEmpty();
    m_navmeshVBO.dirty = true;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setNavmeshOverlayVisible(bool visible)
{
    if (navmeshEnabled == visible)
        return;
    navmeshEnabled = visible;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setNpcSpawnMarkers(const QVector<QVector3D>& markers)
{
    m_npcSpawnMarkers = markers;
    m_npcSpawnVBO.dirty = true;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setNavmeshTopologyData(const QVector<QVector3D>& vertices,
                                               const QVector<QVector3D>& triangleFaces,
                                               const QVector<QVector3D>& regularEdges,
                                               const QVector<QVector3D>& coverEdges,
                                               const QVector<QVector3D>& portalEdges,
                                               const QVector<QVector3D>& waterEdges,
                                               const QVector<QVector3D>& disconnectedFaces)
{
    navmeshVertices = vertices;
    navmeshTriangles = triangleFaces;
    navmeshRegularEdges = regularEdges;
    navmeshCoverEdges = coverEdges;
    navmeshPortalEdges = portalEdges;
    navmeshWaterEdges = waterEdges;
    navmeshDisconnectedFaces = disconnectedFaces;
    navmeshEnabled = !navmeshTriangles.isEmpty() || !navmeshVertices.isEmpty();

    m_navmeshVBO.dirty = true;
    m_navmeshEdgesVBO.dirty = true;
    m_navmeshCoverEdgesVBO.dirty = true;
    m_navmeshPortalEdgesVBO.dirty = true;
    m_navmeshWaterEdgesVBO.dirty = true;
    m_navmeshVerticesVBO.dirty = true;
    m_navmeshDisconnectedVBO.dirty = true;
    glWidget->update();
}

void NifViewportWidget::setSelectedNavmeshVertex(int index)
{
    mSelectedNavmeshVertex = index;
    m_navmeshVerticesVBO.dirty = true;
    glWidget->update();
}

void NifViewportWidget::setSelectedNavmeshEdge(int v0, int v1)
{
    mSelectedNavmeshEdge = { v0, v1 };
    m_navmeshEdgesVBO.dirty = true;
    glWidget->update();
}

void NifViewportWidget::setSelectedNavmeshTriangle(int index)
{
    highlightNavmeshTriangle(index);
}

void NifViewportWidget::setPathData(const QVector<QVector3D>& waypoints)
{
    pathWaypoints = waypoints;
    pathEnabled = !waypoints.isEmpty();
    m_pathVBO.dirty = true;
    glWidget->update();
}

void NifViewportWidget::highlightNavmeshTriangle(int index)
{
    mHighlightedTriangle = index;
    m_highlightTriVBO.dirty = true;
    glWidget->update();
}

void NifViewportWidget::setCellReferences(const QVector<ViewportCellRef>& refs)
{
    cellReferences = refs;
    if (mSelectedRefIndex >= cellReferences.size()) {
        mSelectedRefIndex = -1;
    }
    m_cellRefVBO.dirty = true;
    m_cellRefSolidVBO.dirty = true;
    m_cellGridVBO.dirty = true;
    // Loading a model parses a NIF, streams a .mesh out of a BA2 and uploads
    // GPU buffers. Doing that from inside paintEvent means the first frame of
    // every new cell blocks the UI thread once per unique model. Warm the cache
    // here instead: it is still the UI thread, but it happens once, and the
    // subsequent frames are pure draws.
    for (const ViewportCellRef& ref : refs) {
        if (ref.enabled && !ref.modelPath.isEmpty())
            getOrLoadCellModel(ref.modelPath);
    }
    glWidget->update();
}

void NifViewportWidget::setTerrainRing(qint32 centerCellX, qint32 centerCellY, const QVector<TerrainTileInput>& ring, float cellUnits)
{
    m_terrain.hasTerrain = false;
    m_terrain.centerCellX = centerCellX;
    m_terrain.centerCellY = centerCellY;
    m_terrain.cellX = centerCellX;
    m_terrain.cellY = centerCellY;
    m_terrain.cellUnits = cellUnits;

    for (int ty = 0; ty < 3; ++ty)
        for (int tx = 0; tx < 3; ++tx)
            m_terrain.tiles[ty][tx].active = false;

    for (const auto& input : ring)
    {
        int dx = input.cellX - centerCellX;
        int dy = input.cellY - centerCellY;
        if (dx < -1 || dx > 1 || dy < -1 || dy > 1)
            continue;
        auto& tile = m_terrain.tiles[dy + 1][dx + 1];
        tile.active = true;
        tile.cellX = input.cellX;
        tile.cellY = input.cellY;
        tile.baseHeight = input.baseHeight;

        if (input.isDecoded)
        {
            for (int r = 0; r < 33; ++r)
                for (int c = 0; c < 33; ++c)
                    tile.heights[r][c] = input.decodedHeights[r][c];
        }
        else if (input.heightData)
        {
            // Decode cumulative deltas
            float rowHeight = input.baseHeight;
            for (int row = 0; row < 33; ++row)
            {
                rowHeight += static_cast<float>(input.heightData[row][0]) * 8.0f;
                tile.heights[row][0] = rowHeight;
                float colHeight = rowHeight;
                for (int col = 1; col < 33; ++col)
                {
                    colHeight += static_cast<float>(input.heightData[row][col]) * 8.0f;
                    tile.heights[row][col] = colHeight;
                }
            }
        }
        else
        {
            tile.active = false;
            continue;
        }

        if (dx == 0 && dy == 0)
        {
            m_terrain.hasTerrain = true;
            m_terrain.baseHeight = input.baseHeight;
            for (int r = 0; r < 33; ++r)
                for (int c = 0; c < 33; ++c)
                    m_terrain.heightGrid[r][c] = tile.heights[r][c];
        }
    }

    if (!m_terrain.hasTerrain && !ring.isEmpty())
        m_terrain.hasTerrain = true;

    // Stitch shared edges between adjacent active tiles in the 3x3 ring so
    // floating-point or delta-accumulation differences never open dark seams.
    for (int ty = 0; ty < 3; ++ty)
    {
        for (int tx = 0; tx < 3; ++tx)
        {
            auto& tile = m_terrain.tiles[ty][tx];
            if (!tile.active)
                continue;
            if (tx + 1 < 3 && m_terrain.tiles[ty][tx + 1].active)
            {
                const auto& right = m_terrain.tiles[ty][tx + 1];
                for (int r = 0; r < 33; ++r)
                    tile.heights[r][32] = right.heights[r][0];
            }
            if (ty + 1 < 3 && m_terrain.tiles[ty + 1][tx].active)
            {
                const auto& top = m_terrain.tiles[ty + 1][tx];
                for (int c = 0; c < 33; ++c)
                    tile.heights[32][c] = top.heights[0][c];
            }
            if (tx + 1 < 3 && ty + 1 < 3 && m_terrain.tiles[ty + 1][tx + 1].active)
            {
                tile.heights[32][32] = m_terrain.tiles[ty + 1][tx + 1].heights[0][0];
            }
        }
    }

    QVector<TerrainVertex> terrainVerts;
    QVector<OverlayVertex> solidVerts;
    QVector<OverlayVertex> wireVerts;
    const QVector3D baseColor(0.28f, 0.35f, 0.22f); // Earthy foliage green fallback
    const QVector3D lightDir = QVector3D(0.3f, 0.4f, 0.86f).normalized();
    const QVector3D wireColor(0.20f, 0.25f, 0.16f);
    const float quadStep = cellUnits / 32.0f;
    const float uvScale = 1.0f / 512.0f;

    for (int ty = 0; ty < 3; ++ty)
    {
        for (int tx = 0; tx < 3; ++tx)
        {
            const auto& tile = m_terrain.tiles[ty][tx];
            if (!tile.active)
                continue;

            const float minX = tile.cellX * cellUnits;
            const float minY = tile.cellY * cellUnits;
            QVector3D worldPos[33][33];
            for (int y = 0; y < 33; ++y)
            {
                for (int x = 0; x < 33; ++x)
                {
                    worldPos[y][x] = QVector3D(minX + x * quadStep, minY + y * quadStep, tile.heights[y][x]);
                }
            }
            for (int y = 0; y < 32; ++y)
            {
                for (int x = 0; x < 32; ++x)
                {
                    const QVector3D& p00 = worldPos[y][x];
                    const QVector3D& p10 = worldPos[y][x + 1];
                    const QVector3D& p11 = worldPos[y + 1][x + 1];
                    const QVector3D& p01 = worldPos[y + 1][x];

                    const QVector2D uv00(p00.x() * uvScale, p00.y() * uvScale);
                    const QVector2D uv10(p10.x() * uvScale, p10.y() * uvScale);
                    const QVector2D uv11(p11.x() * uvScale, p11.y() * uvScale);
                    const QVector2D uv01(p01.x() * uvScale, p01.y() * uvScale);

                    // Tri 1: p00, p10, p11
                    QVector3D n1 = QVector3D::crossProduct(p10 - p00, p11 - p00).normalized();
                    float diff1 = qBound(0.40f, 0.5f + 0.5f * QVector3D::dotProduct(n1, lightDir), 1.0f);
                    QVector3D c1 = baseColor * diff1;

                    terrainVerts.append({p00, n1, uv00, c1});
                    terrainVerts.append({p10, n1, uv10, c1});
                    terrainVerts.append({p11, n1, uv11, c1});

                    solidVerts.append({p00, c1});
                    solidVerts.append({p10, c1});
                    solidVerts.append({p11, c1});

                    // Tri 2: p00, p11, p01
                    QVector3D n2 = QVector3D::crossProduct(p11 - p00, p01 - p00).normalized();
                    float diff2 = qBound(0.40f, 0.5f + 0.5f * QVector3D::dotProduct(n2, lightDir), 1.0f);
                    QVector3D c2 = baseColor * diff2;

                    terrainVerts.append({p00, n2, uv00, c2});
                    terrainVerts.append({p11, n2, uv11, c2});
                    terrainVerts.append({p01, n2, uv01, c2});

                    solidVerts.append({p00, c2});
                    solidVerts.append({p11, c2});
                    solidVerts.append({p01, c2});

                    // Wire edges
                    wireVerts.append({p00, wireColor});
                    wireVerts.append({p10, wireColor});
                    wireVerts.append({p00, wireColor});
                    wireVerts.append({p01, wireColor});
                }
            }
        }
    }

    m_terrainMeshVBO.stage(terrainVerts);
    m_terrainSolidVBO.stage(solidVerts, GL_TRIANGLES);
    m_terrainWireVBO.stage(wireVerts, GL_LINES);
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setTerrainHeightData(qint32 cellX, qint32 cellY, float baseHeight, const qint8 heightData[33][33])
{
    TerrainTileInput input;
    input.cellX = cellX;
    input.cellY = cellY;
    input.baseHeight = baseHeight;
    input.heightData = heightData;
    setTerrainRing(cellX, cellY, {input});
}

void NifViewportWidget::clearTerrain()
{
    m_terrain.hasTerrain = false;
    for (int ty = 0; ty < 3; ++ty)
        for (int tx = 0; tx < 3; ++tx)
            m_terrain.tiles[ty][tx].active = false;
    m_terrainMeshVBO.stage(QVector<TerrainVertex>());
    m_terrainSolidVBO.stage(QVector<OverlayVertex>(), GL_TRIANGLES);
    m_terrainWireVBO.stage(QVector<OverlayVertex>(), GL_LINES);
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setTerrainTexture(const QString& texturePath)
{
    if (m_terrainTexturePath == texturePath && m_terrainTexture)
        return;

    m_terrainTexturePath = texturePath;
    if (m_terrainTexture) {
        delete m_terrainTexture;
        m_terrainTexture = nullptr;
    }

    if (texturePath.isEmpty()) {
        if (glWidget) glWidget->update();
        return;
    }

    QImage img = loadTextureImage(texturePath);
    if (!img.isNull()) {
        m_terrainTexture = new QOpenGLTexture(img);
        m_terrainTexture->setMinificationFilter(QOpenGLTexture::LinearMipMapLinear);
        m_terrainTexture->setMagnificationFilter(QOpenGLTexture::Linear);
        m_terrainTexture->setWrapMode(QOpenGLTexture::Repeat);
        m_terrainTexture->generateMipMaps();
        LOG_INFO(QString("NifViewportWidget: loaded landscape texture: %1").arg(texturePath));
    } else {
        LOG_WARNING(QString("NifViewportWidget: failed to load landscape texture: %1").arg(texturePath));
    }
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setWaterPlane(bool enabled, float waterHeight, qint32 cellX, qint32 cellY, float cellUnits)
{
    m_terrain.hasWater = enabled;
    m_terrain.waterHeight = waterHeight;
    m_terrain.waterCellX = cellX;
    m_terrain.waterCellY = cellY;

    if (!enabled) {
        m_waterSolidVBO.stage(QVector<OverlayVertex>(), GL_TRIANGLES);
        if (glWidget) glWidget->update();
        return;
    }

    const float minX = (cellX - 1) * cellUnits;
    const float maxX = (cellX + 2) * cellUnits;
    const float minY = (cellY - 1) * cellUnits;
    const float maxY = (cellY + 2) * cellUnits;
    const float z = waterHeight;

    const QVector3D waterCol(0.12f, 0.38f, 0.55f);
    QVector<OverlayVertex> waterVerts;
    waterVerts.reserve(6);

    QVector3D w00(minX, minY, z);
    QVector3D w10(maxX, minY, z);
    QVector3D w11(maxX, maxY, z);
    QVector3D w01(minX, maxY, z);

    waterVerts.append({w00, waterCol});
    waterVerts.append({w10, waterCol});
    waterVerts.append({w11, waterCol});

    waterVerts.append({w00, waterCol});
    waterVerts.append({w11, waterCol});
    waterVerts.append({w01, waterCol});

    m_waterSolidVBO.stage(waterVerts, GL_TRIANGLES);
    if (glWidget) glWidget->update();
}

float NifViewportWidget::terrainHeightAt(float worldX, float worldY, float defaultZ) const
{
    if (!m_terrain.hasTerrain)
        return defaultZ;

    const float cUnits = (m_terrain.cellUnits > 0.0f) ? m_terrain.cellUnits : 4096.0f;
    float relCellX = (worldX - m_terrain.centerCellX * cUnits) / cUnits;
    float relCellY = (worldY - m_terrain.centerCellY * cUnits) / cUnits;
    int dx = static_cast<int>(std::floor(relCellX));
    int dy = static_cast<int>(std::floor(relCellY));

    if (dx < -1 || dx > 1 || dy < -1 || dy > 1)
        return defaultZ;

    const auto& tile = m_terrain.tiles[dy + 1][dx + 1];
    if (!tile.active)
        return defaultZ;

    const float minX = tile.cellX * cUnits;
    const float minY = tile.cellY * cUnits;
    const float quadStep = cUnits / 32.0f;
    const float fx = (worldX - minX) / quadStep;
    const float fy = (worldY - minY) / quadStep;
    if (fx < 0.0f || fx > 32.0f || fy < 0.0f || fy > 32.0f)
        return defaultZ;

    int x0 = qBound(0, static_cast<int>(std::floor(fx)), 31);
    int y0 = qBound(0, static_cast<int>(std::floor(fy)), 31);
    int x1 = x0 + 1;
    int y1 = y0 + 1;
    float tx = fx - x0;
    float ty = fy - y0;
    float h00 = tile.heights[y0][x0];
    float h10 = tile.heights[y0][x1];
    float h01 = tile.heights[y1][x0];
    float h11 = tile.heights[y1][x1];
    float h0 = h00 * (1.0f - tx) + h10 * tx;
    float h1 = h01 * (1.0f - tx) + h11 * tx;
    return h0 * (1.0f - ty) + h1 * ty;
}
void NifViewportWidget::setSelectedRefIndex(int index)
{
    if (index < -1 || index >= cellReferences.size()) {
        index = -1;
    }
    const bool changed = (mSelectedRefIndex != index);
    mSelectedRefIndex = index;
    mHoverAxis = -1;
    mHoverRefIndex = -1;
    m_cellRefVBO.dirty = true;
    m_cellRefSolidVBO.dirty = true;
    rebuildPivot();
    updatePivotInfo();
    updateCoordinateReadout();
    if (index >= 0)
    {
        mSelectedRefIndices.clear();
        mSelectedRefIndices.append(index);
    }
    else
    {
        mSelectedRefIndices.clear();
    }
    if (changed)
        glWidget->update();
}

void NifViewportWidget::focusOnReference(const QVector3D& gameUnitsPos)
{
    cameraPos = gameUnitsPos;
    if (qAbs(rotationX) < 5.0f && qAbs(rotationY) < 5.0f) {
        rotationX = -35.0f;
        rotationY = -45.0f;
    }
    updateCamera();
}

void NifViewportWidget::setSelectedRefByDataIndex(int dataIndex)
{
    for (int i = 0; i < cellReferences.size(); ++i)
    {
        if (cellReferences[i].dataIndex == dataIndex)
        {
            setSelectedRefIndex(i);
            focusOnReference(cellReferences[i].position);
            return;
        }
    }
    setSelectedRefIndex(-1);
}

void NifViewportWidget::setSelectedRefIndices(const QVector<int>& indices)
{
    QVector<int> cleaned;
    for (int index : indices)
    {
        if (index >= 0 && index < cellReferences.size() && !cleaned.contains(index))
            cleaned.append(index);
    }
    std::sort(cleaned.begin(), cleaned.end());
    mSelectedRefIndex = cleaned.isEmpty() ? -1 : cleaned.last();
    mSelectedRefIndices = cleaned;
    mHoverAxis = -1;
    mHoverRefIndex = -1;
    m_cellRefVBO.dirty = true;
    m_cellRefSolidVBO.dirty = true;
    rebuildPivot();
    updatePivotInfo();
    updateCoordinateReadout();
    QVector<int> dataIndices;
    for (int index : cleaned)
        dataIndices.append(cellReferences[index].dataIndex);
    emit multiSelectionChanged(dataIndices);
    if (glWidget) glWidget->update();
}

void NifViewportWidget::selectMarqueeRect(const QRect& rect)
{
    if (rect.width() < 3 && rect.height() < 3)
        return;
    const gizmo::ViewTransform t = currentViewTransform();
    const QRect bounds = rect.normalized();
    QVector<int> hits;
    for (int i = 0; i < cellReferences.size(); ++i)
    {
        const QVector3D s = gizmo::worldToScreen(t, cellReferences[i].position);
        if (bounds.contains(QPoint(qRound(s.x()), qRound(s.y()))))
            hits.append(i);
    }
    setSelectedRefIndices(hits);
}

void NifViewportWidget::updateParticleSystem(const ParticleSystemData* data)
{
    if (m_particleSystem) {
        m_particleSystem->setSettings(data);
    }
}

void NifViewportWidget::clear()
{
    LOG_DEBUG("Clearing viewport");
    nifParser.reset();
    currentNifFile.clear();
    nifFileDir.clear();
    vertices.clear();
    normals.clear();
    uvs.clear();
    indices.clear();
    shapeIndexRanges.clear();
    shapeBaseColors.clear();
    shapeTexturePaths.clear();
    shapeAlphaMaskPaths.clear();
    shapeRoughnessPaths.clear();
    shapeMetalnessPaths.clear();
    shapeAlphaModes.clear();
    shapeOpacity.clear();
    shapeSpecularColors.clear();
    shapeSpecularExponents.clear();
    shapeEmissionColors.clear();
    shapeBounds.clear();
    shapeNames.clear();
    shapeVertexRanges.clear();
    shapeSources.clear();
    shapeSkinBones.clear();
    shapeSkinWeights.clear();
    navmeshTriangles.clear();
    navmeshVertices.clear();
    navmeshRegularEdges.clear();
    navmeshCoverEdges.clear();
    navmeshPortalEdges.clear();
    navmeshWaterEdges.clear();
    navmeshDisconnectedFaces.clear();
    mSelectedNavmeshVertex = -1;
    mHighlightedTriangle = -1;
    navmeshEnabled = false;
    m_npcSpawnMarkers.clear();
    pathWaypoints.clear();
    cellReferences.clear();
    mSelectedRefIndex = -1;
    mHoverRefIndex = -1;
    mGizmoDragging = false;
    mGizmoAxis = -1;
    mHoverAxis = -1;
    cellGridEnabled = false;
    collisionEnabled = false;
    meshBuilt = false;
    m_meshDirty = false;

        m_navmeshVBO.clear();
        m_navmeshEdgesVBO.clear();
        m_navmeshCoverEdgesVBO.clear();
        m_navmeshPortalEdgesVBO.clear();
        m_navmeshWaterEdgesVBO.clear();
        m_navmeshVerticesVBO.clear();
        m_navmeshDisconnectedVBO.clear();
        m_npcSpawnVBO.clear();
        m_pathVBO.clear();
        m_bboxVBO.clear();
        m_gridVBO.clear();
        m_highlightTriVBO.clear();
        m_collisionVBO.clear();
        m_axisVBO_R.clear();
        m_axisVBO_G.clear();
        m_axisVBO_B.clear();
        m_cellGridVBO.clear();
        m_cellRefVBO.clear();
        m_cellRefSolidVBO.clear();
        m_primitiveVBO.stage(QVector<OverlayVertex>(), GL_TRIANGLES);
        m_nodeAxisVBO_R.clear();
        m_nodeAxisVBO_G.clear();
        m_nodeAxisVBO_B.clear();
        m_translateGizmoVBO.clear();
        m_rotateGizmoVBO.clear();
        m_scaleGizmoVBO.clear();
        m_terrainSolidVBO.stage(QVector<OverlayVertex>(), GL_TRIANGLES);
        m_terrainWireVBO.stage(QVector<OverlayVertex>(), GL_LINES);
        m_waterSolidVBO.stage(QVector<OverlayVertex>(), GL_TRIANGLES);
        m_tracerBeams.clear();
        m_tracerVBO.stage(QVector<OverlayVertex>(), GL_LINES);
        clearTextures();

    hierarchyTree->clear();
    nodeCumulativeTransforms.clear();
    shapeOwnerNode.clear();
    selectedNode = nullptr;
    nodeInfoLabel->setText(tr("No node selected"));

    selectedShape = -1;
    m_pivotVisible = false;
    m_pivotVerts.clear();
    m_pivotVBO.dirty = true;
    if (m_pivotInfoLabel) {
        m_pivotInfoLabel->setText(tr("No pivot"));
    }
    if (m_shapePickerCombo) {
        m_shapePickerCombo->blockSignals(true);
        m_shapePickerCombo->clear();
        m_shapePickerCombo->blockSignals(false);
    }

    if (animState) {
        animState->stop();
        animToolbar->setVisible(false);
        animBlendToolbar->setVisible(false);
        animClipCombo->clear();
        animTimeLabel->setText("0:00 / 0:00");
        animTimeline->setValue(0);
    }
    delete nifAnimData;
    nifAnimData = nullptr;
    restVertices.clear();
    restNormals.clear();

    if (m_particleSystem) {
        m_particleSystem->stop();
        m_particleSystem->reset();
    }
    if (m_particleToolbar) {
        m_particleToolbar->setVisible(false);
    }

    glWidget->update();
}

void NifViewportWidget::setupOpenGL()
{
    // Tear down any previous GL resources so both context recreation (e.g. ADS
    // dock reparenting/tabbing) and retry after a failed link start clean and
    // never accumulate duplicate shader sources into the same program.
    if (shaderProgram) {
        shaderProgram->release();
        delete shaderProgram;
        shaderProgram = nullptr;
    }
    if (m_overlayShader) {
        m_overlayShader->release();
        delete m_overlayShader;
        m_overlayShader = nullptr;
    }
    if (m_terrainShader) {
        m_terrainShader->release();
        delete m_terrainShader;
        m_terrainShader = nullptr;
    }
    if (vbo.isCreated()) vbo.destroy();
    if (ibo.isCreated()) ibo.destroy();
    if (vao.isCreated()) vao.destroy();

    vbo.create();
    ibo.create();
    vao.create();
    m_meshDirty = true;
    texturesBuilt = false;
    m_flushCellModels = true;
    m_cellRefVBO.dirty = true;
    m_cellRefSolidVBO.dirty = true;
    m_cellGridVBO.dirty = true;

    setupShaders();
    if (!shaderProgram || !shaderProgram->isLinked()) {
        m_lastRenderError = shaderProgram ? shaderProgram->log()
                                          : QStringLiteral("no mesh shader program");
        return;
    }

    if (!m_overlayShader) {
        m_overlayShader = new QOpenGLShaderProgram(this);
        m_overlayShader->addShaderFromSourceCode(QOpenGLShader::Vertex, overlayVertexShaderSrc);
        m_overlayShader->addShaderFromSourceCode(QOpenGLShader::Fragment, overlayFragmentShaderSrc);
        // Index bindings replace layout(location=) so the sources stay GLSL 1.30.
        m_overlayShader->bindAttributeLocation("aPos", 0);
        m_overlayShader->bindAttributeLocation("aColor", 1);
        if (!m_overlayShader->link()) {
            m_lastRenderError = m_overlayShader->log();
            return;
        }
    }
    if (!m_terrainShader) {
        static const char* terrainVertexShaderSrc =
            "#version 130\n"
            "attribute vec3 aPos;\n"
            "attribute vec3 aNormal;\n"
            "attribute vec2 aTexCoord;\n"
            "attribute vec3 aColor;\n"
            "varying vec2 vTexCoord;\n"
            "varying vec3 vNormal;\n"
            "varying vec3 vColor;\n"
            "uniform mat4 u_mvp;\n"
            "void main() {\n"
            "    vTexCoord = aTexCoord;\n"
            "    vNormal = aNormal;\n"
            "    vColor = aColor;\n"
            "    gl_Position = u_mvp * vec4(aPos, 1.0);\n"
            "}\n";

        static const char* terrainFragmentShaderSrc =
            "#version 130\n"
            "varying vec2 vTexCoord;\n"
            "varying vec3 vNormal;\n"
            "varying vec3 vColor;\n"
            "uniform sampler2D u_diffuse;\n"
            "uniform bool u_useTexture;\n"
            "uniform vec3 u_lightDir;\n"
            "uniform vec3 u_lightColor;\n"
            "uniform float u_ambient;\n"
            "void main() {\n"
            "    vec3 n = normalize(vNormal);\n"
            "    float diff = clamp(dot(n, u_lightDir) * 0.5 + 0.5, 0.25, 1.0);\n"
            "    vec4 texColor = u_useTexture ? texture2D(u_diffuse, vTexCoord) : vec4(vColor, 1.0);\n"
            "    vec3 lighting = u_lightColor * diff + vec3(u_ambient);\n"
            "    gl_FragColor = vec4(texColor.rgb * lighting, 1.0);\n"
            "}\n";

        m_terrainShader = new QOpenGLShaderProgram(this);
        m_terrainShader->addShaderFromSourceCode(QOpenGLShader::Vertex, terrainVertexShaderSrc);
        m_terrainShader->addShaderFromSourceCode(QOpenGLShader::Fragment, terrainFragmentShaderSrc);
        m_terrainShader->bindAttributeLocation("aPos", 0);
        m_terrainShader->bindAttributeLocation("aNormal", 1);
        m_terrainShader->bindAttributeLocation("aTexCoord", 2);
        m_terrainShader->bindAttributeLocation("aColor", 3);
        if (!m_terrainShader->link()) {
            LOG_WARNING(QString("Failed to link terrain shader: %1").arg(m_terrainShader->log()));
        }
    }

    m_lastRenderError.clear();
    LOG_DEBUG("OpenGL initialized");
}

void NifViewportWidget::setupShaders()
{
    if (!shaderProgram) {
        shaderProgram = new QOpenGLShaderProgram();
    } else {
        shaderProgram->removeAllShaders();
    }

    const QString vertexShaderSource = R"(
        #version 130
        in vec3 aPosition;
        in vec3 aNormal;
        in vec2 aTexCoord;
        in vec4 aColor;
        in vec4 aBoneIndices0;
        in vec4 aBoneWeights0;
        in vec4 aBoneIndices1;
        in vec4 aBoneWeights1;

        uniform mat4 mModel;
        uniform mat4 mView;
        uniform mat4 mProjection;
        uniform bool uSkinned;
        uniform mat4 uBones[128];

        out vec3 vNormal;
        out vec2 vTexCoord;
        out vec4 vColor;

        void main()
        {
            vec4 position = vec4(aPosition, 1.0);
            vec3 normal = aNormal;
            if (uSkinned) {
                // Unrolled: GLSL 1.30 forbids variable indexing into vectors, and
                // mat3(mat4) is a 3.x-only conversion.
                mat4 skin = aBoneWeights0.x * uBones[int(aBoneIndices0.x)] + aBoneWeights0.y * uBones[int(aBoneIndices0.y)]
                          + aBoneWeights0.z * uBones[int(aBoneIndices0.z)] + aBoneWeights0.w * uBones[int(aBoneIndices0.w)]
                          + aBoneWeights1.x * uBones[int(aBoneIndices1.x)] + aBoneWeights1.y * uBones[int(aBoneIndices1.y)]
                          + aBoneWeights1.z * uBones[int(aBoneIndices1.z)] + aBoneWeights1.w * uBones[int(aBoneIndices1.w)];
                position = skin * position;
                normal = (skin * vec4(aNormal, 0.0)).xyz;
            }
            gl_Position = mProjection * mView * mModel * position;
            vNormal = normal;
            vTexCoord = aTexCoord;
            vColor = aColor;
        }
    )";

    const QString fragmentShaderSource = R"(
        #version 130
        in vec3 vNormal;
        in vec2 vTexCoord;
        in vec4 vColor;

        out vec4 FragColor;

        uniform vec3 lightDir;
        uniform vec3 lightColor;
        uniform vec3 objectColor;
        uniform float shininess;
        uniform vec3 emissionColor;
        uniform float opacity;
        uniform float ambientStrength;
        uniform float specularStrength;
        uniform vec3 specularColor;
        uniform sampler2D tex;
        uniform sampler2D alphaTex;
        uniform sampler2D roughnessTex;
        uniform sampler2D metalnessTex;
        uniform bool useTexture;
        uniform bool useAlphaMask;
        uniform bool useRoughnessTex;
        uniform bool useMetalnessTex;

        void main()
        {
            if (useAlphaMask && texture(alphaTex, vTexCoord).r < 0.5)
                discard;

            vec3 N = normalize(vNormal);
            if (!gl_FrontFacing) N = -N;
            vec3 L = normalize(lightDir);
            vec3 V = vec3(0.0, 0.0, 1.0);
            vec3 H = normalize(L + V);

            vec4 texColor = useTexture ? texture(tex, vTexCoord) : vec4(1.0);
            vec3 baseCol = clamp(objectColor * vColor.rgb * texColor.rgb, 0.0, 1.0);

            // Cook-Torrance GGX PBR driven by Starfield/FO4 roughness & metalness maps
            float rough = useRoughnessTex ? clamp(texture(roughnessTex, vTexCoord).r, 0.08, 1.0) : 0.55;
            float metal = useMetalnessTex ? clamp(texture(metalnessTex, vTexCoord).r, 0.0, 1.0) : 0.08;

            vec3 F0 = mix(vec3(0.04), baseCol, metal);
            float NdotL = max(dot(N, L), 0.0);
            float NdotV = max(dot(N, V), 0.001);
            float NdotH = max(dot(N, H), 0.0);
            float VdotH = max(dot(V, H), 0.0);

            vec3 F = F0 + (vec3(1.0) - F0) * pow(1.0 - VdotH, 5.0);
            float a = rough * rough;
            float a2 = a * a;
            float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
            float D = a2 / max(3.14159265 * denom * denom, 0.0001);
            float k = (rough + 1.0) * (rough + 1.0) * 0.125;
            float G = (NdotV / (NdotV * (1.0 - k) + k)) * (NdotL / (NdotL * (1.0 - k) + k));
            vec3 specPbr = (D * G * F) / max(4.0 * NdotV * NdotL, 0.001) * specularStrength;

            vec3 kD = (vec3(1.0) - F) * (1.0 - metal);
            vec3 direct = (kD * baseCol + specPbr * specularColor) * lightColor * NdotL;

            // Hemisphere sky/ground ambient + subtle opposing fill light
            vec3 Lfill = normalize(vec3(-L.x, -L.y * 0.5, 0.6));
            float fillNdotL = max(dot(N, Lfill), 0.0);
            float hemi = 0.5 + 0.5 * N.z;
            vec3 envCol = mix(vec3(0.34, 0.32, 0.30), vec3(0.82, 0.86, 0.92), hemi);
            vec3 ambientPbr = ambientStrength * envCol * mix(baseCol, baseCol * 0.55 + F0 * 0.45, metal);
            vec3 fillLight = 0.22 * kD * baseCol * fillNdotL;

            vec3 color = ambientPbr + direct + fillLight + emissionColor * baseCol;
            // ACES filmic tone map keeps bright metallic highlights rich instead of blowing out
            color = (color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14);

            FragColor = vec4(clamp(color, 0.0, 1.0), texColor.a * vColor.a * opacity);
        }
    )";

    shaderProgram->addShaderFromSourceCode(QOpenGLShader::Vertex, vertexShaderSource);
    shaderProgram->addShaderFromSourceCode(QOpenGLShader::Fragment, fragmentShaderSource);
    // Index bindings replace layout(location=) so the sources stay GLSL 1.30.
    shaderProgram->bindAttributeLocation("aPosition", 0);
    shaderProgram->bindAttributeLocation("aNormal", 1);
    shaderProgram->bindAttributeLocation("aTexCoord", 2);
    shaderProgram->bindAttributeLocation("aColor", 3);
    shaderProgram->bindAttributeLocation("aBoneIndices0", 4);
    shaderProgram->bindAttributeLocation("aBoneWeights0", 5);
    shaderProgram->bindAttributeLocation("aBoneIndices1", 6);
    shaderProgram->bindAttributeLocation("aBoneWeights1", 7);
    if (!shaderProgram->link()) {
        LOG_ERROR(QString("Mesh shader link failed: %1").arg(shaderProgram->log()));
        return;
    }

    shaderProgram->bind();

    shaderProgram->setUniformValue("lightDir", mLightDir);
    shaderProgram->setUniformValue("lightColor", mLightColor);
    shaderProgram->setUniformValue("shininess", 32.0f);
    shaderProgram->setUniformValue("objectColor", QVector3D(0.7f, 0.7f, 0.8f));
    shaderProgram->setUniformValue("emissionColor", QVector3D(0.0f, 0.0f, 0.0f));
    shaderProgram->setUniformValue("opacity", 1.0f);
    shaderProgram->setUniformValue("ambientStrength", 0.65f);
    shaderProgram->setUniformValue("specularStrength", 1.0f);
    shaderProgram->setUniformValue("specularColor", QVector3D(0.0f, 0.0f, 0.0f));

    shaderProgram->release();
}

void NifViewportWidget::buildMesh()
{
    vertices.clear();
    normals.clear();
    uvs.clear();
    indices.clear();
    shapeIndexRanges.clear();
    shapeBaseColors.clear();
    shapeTexturePaths.clear();
    shapeAlphaMaskPaths.clear();
    shapeRoughnessPaths.clear();
    shapeMetalnessPaths.clear();
    shapeAlphaModes.clear();
    shapeOpacity.clear();
    shapeSpecularColors.clear();
    shapeSpecularExponents.clear();
    shapeEmissionColors.clear();
    shapeBounds.clear();
    shapeNames.clear();
    shapeOwnerNode.clear();
    shapeVertexRanges.clear();
    shapeSources.clear();
    shapeSkinBones.clear();
    shapeSkinWeights.clear();
    clearTextures();
    texturesBuilt = false;

    Nif::Node* root = nifParser->getRoot();
    if (!root) {
        meshBuilt = false;
        return;
    }

    QMatrix4x4 identity;
    buildMeshFromNode(root, identity);

    // Capture skin bind poses at rest pose (§8.1). nodeCumulativeTransforms
    // currently holds the rest-pose walk, so each bone's bind inverse is its
    // rest world transform inverted. Bones missing from the table (or with a
    // singular rest matrix) disqualify the shape's skinning: it renders rigid.
    for (int s = 0; s < shapeSources.size(); ++s) {
        Nif::Node* srcNode = shapeSources[s].first;
        const int si = shapeSources[s].second;
        if (!srcNode || si < 0 || si >= srcNode->shapes.size())
            continue;
        const Nif::TriShape& src = srcNode->shapes[si];
        if (!src.isSkinned())
            continue;
        QVector<ShapeSkinBone> bones;
        bool bonesOk = !src.skinBones.isEmpty();
        for (const auto& sb : src.skinBones) {
            if (!sb.boneNode || !nodeCumulativeTransforms.contains(sb.boneNode)) {
                bonesOk = false;
                break;
            }
            bool invertible = false;
            const QMatrix4x4 inv =
                nodeCumulativeTransforms[sb.boneNode].inverted(&invertible);
            if (!invertible) {
                bonesOk = false;
                break;
            }
            ShapeSkinBone bone;
            bone.bone = sb.boneNode;
            bone.bindInverse = inv;
            bones.append(bone);
        }
        if (!bonesOk)
            continue;
        QVector<ShapeSkinWeight> weights;
        for (const auto& sw : src.skinWeights) {
            if (sw.bone >= static_cast<quint32>(bones.size()))
                continue;
            if (sw.vertex >= static_cast<quint32>(src.vertices.size()))
                continue;
            if (sw.weight <= 0.0f)
                continue;
            ShapeSkinWeight w;
            w.localVertex = static_cast<int>(sw.vertex);
            w.bone = static_cast<int>(sw.bone);
            w.weight = sw.weight;
            weights.append(w);
        }
        if (weights.isEmpty())
            continue;
        shapeSkinBones[s] = bones;
        shapeSkinWeights[s] = weights;
    }
    shapeSkinPalettes.clear();
    shapeSkinPalettes.resize(shapeSkinBones.size());

    meshBuilt = !vertices.isEmpty();
    restVertices = vertices;
    restNormals = normals;

    // Framing bounds come from the world-space vertices, not the per-shape
    // local bounds: this is what the preview camera needs to fit the object.
    // Trim extreme 1% outlier vertices (e.g., detached attachment/bone helper
    // specks in Starfield NIFs) so they cannot pull the framing off-center.
    if (vertices.isEmpty()) {
        m_modelCentre = QVector3D(0.0f, 0.0f, 0.0f);
        m_modelRadius = 0.0f;
    } else {
        QVector3D lo = vertices.first(), hi = vertices.first();
        for (const QVector3D& v : vertices) {
            lo.setX(qMin(lo.x(), v.x())); lo.setY(qMin(lo.y(), v.y())); lo.setZ(qMin(lo.z(), v.z()));
            hi.setX(qMax(hi.x(), v.x())); hi.setY(qMax(hi.y(), v.y())); hi.setZ(qMax(hi.z(), v.z()));
        }
        if (vertices.size() >= 64) {
            const int n = vertices.size();
            const int loIdx = qMax(0, n / 20);
            const int hiIdx = qMin(n - 1, n - 1 - n / 20);
            std::vector<float> xs(static_cast<size_t>(n));
            std::vector<float> ys(static_cast<size_t>(n));
            std::vector<float> zs(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                xs[static_cast<size_t>(i)] = vertices[i].x();
                ys[static_cast<size_t>(i)] = vertices[i].y();
                zs[static_cast<size_t>(i)] = vertices[i].z();
            }
            auto trimmedRange = [loIdx, hiIdx](std::vector<float>& vals, float& outLo, float& outHi) {
                std::nth_element(vals.begin(), vals.begin() + loIdx, vals.end());
                outLo = vals[static_cast<size_t>(loIdx)];
                std::nth_element(vals.begin() + loIdx, vals.begin() + hiIdx, vals.end());
                outHi = vals[static_cast<size_t>(hiIdx)];
            };
            QVector3D tLo, tHi;
            float x0, x1, y0, y1, z0, z1;
            trimmedRange(xs, x0, x1);
            trimmedRange(ys, y0, y1);
            trimmedRange(zs, z0, z1);
            tLo = QVector3D(x0, y0, z0);
            tHi = QVector3D(x1, y1, z1);
            if ((tHi - tLo).length() > 1e-4f) {
                lo = tLo;
                hi = tHi;
            }
        }
        m_modelCentre = (lo + hi) * 0.5f;
        m_modelRadius = 0.5f * (hi - lo).length();
    }

    m_meshDirty = true;
    m_bboxVBO.dirty = true;
    m_collisionVBO.dirty = true;
    populateShapePicker();
    rebuildPivot();
    updatePivotInfo();
}

void NifViewportWidget::clearTextures()
{
    for (auto* tex : shapeTextures) {
        if (tex) delete tex;
    }
    shapeTextures.clear();
    for (auto* tex : shapeMaskTextures) {
        if (tex) delete tex;
    }
    shapeMaskTextures.clear();
    for (auto* tex : shapeRoughnessTextures) {
        if (tex) delete tex;
    }
    shapeRoughnessTextures.clear();
    for (auto* tex : shapeMetalnessTextures) {
        if (tex) delete tex;
    }
    shapeMetalnessTextures.clear();
}

void NifViewportWidget::buildMeshFromNode(Nif::Node* node, const QMatrix4x4& parentTransform)
{
    if (!node) {
        return;
    }

    QMatrix4x4 localTransform = node->transform.localMatrix();

    QMatrix4x4 cumulativeTransform = parentTransform * localTransform;
    nodeCumulativeTransforms[node] = cumulativeTransform;

    for (int si = 0; si < node->shapes.size(); ++si) {
        auto& shape = node->shapes[si];
        const int indexStart = indices.size();
        const unsigned int vertexOffset = vertices.size();

        if (shape.normals.isEmpty()) {
            shape.recalculateNormals();
        }

        QMatrix4x4 shapeTransform = cumulativeTransform * shape.transform.localMatrix();

        for (int vi = 0; vi < shape.vertices.size(); ++vi) {
            const auto& vertex = shape.vertices[vi];
            vertices.append(shapeTransform.map(QVector3D(vertex.x, vertex.y, vertex.z)));

            if (vi < shape.normals.size()) {
                const auto& n = shape.normals[vi];
                normals.append(shapeTransform.mapVector(
                    QVector3D(n.x, n.y, n.z)).normalized());
            } else {
                normals.append(QVector3D(0.0f, 1.0f, 0.0f));
            }

            if (vi < shape.uvs.size()) {
                uvs.append(QVector2D(shape.uvs[vi].u, shape.uvs[vi].v));
            } else {
                uvs.append(QVector2D(0.0f, 0.0f));
            }
        }

        if (!shape.indices.isEmpty()) {
            for (unsigned int idx : shape.indices) {
                indices.push_back(vertexOffset + idx);
            }
        } else {
            for (unsigned int i = 0; i + 2 < shape.vertices.size(); i += 3) {
                indices.push_back(vertexOffset + i);
                indices.push_back(vertexOffset + i + 1);
                indices.push_back(vertexOffset + i + 2);
            }
        }

        const int indexEnd = indices.size();
        shapeIndexRanges.append({indexStart, indexEnd});
        shapeOwnerNode.append(node);
        shapeVertexRanges.append({static_cast<int>(vertexOffset),
                                  static_cast<int>(shape.vertices.size())});
        shapeSources.append({node, si});
        shapeSkinBones.append(QVector<ShapeSkinBone>());
        shapeSkinWeights.append(QVector<ShapeSkinWeight>());
        shapeNames.append(shape.name);
        shapeBaseColors.append(QColor::fromRgbF(
            qBound(0.0f, shape.baseColor.r, 1.0f),
            qBound(0.0f, shape.baseColor.g, 1.0f),
            qBound(0.0f, shape.baseColor.b, 1.0f)));
        // Kept as the NIF names it: ensureTextureIn resolves it against the
        // NIF's directory and then the data dir's archives.
        QString resolvedPath = shape.texture;
        // Fallout 4 names a .bgsm/.bgem rather than a texture; the diffuse map
        // is only recorded in that file's slots.
        const bool bgsmMaterial =
            shape.materialPath.endsWith(QLatin1String(".bgsm"), Qt::CaseInsensitive)
            || shape.materialPath.endsWith(QLatin1String(".bgem"), Qt::CaseInsensitive);
        if (resolvedPath.isEmpty() && bgsmMaterial && !mDataDir.isEmpty()) {
            BgsmFile::Textures tex;
            const QString matPath = AssetResolver::resolveOrExtract(
                BgsmFile::normalizeMaterialPath(shape.materialPath), mDataDir);
            if (!matPath.isEmpty() && BgsmFile::read(matPath, tex))
                resolvedPath = tex.diffuse;
        }
        shapeTexturePaths.append(resolvedPath);
        // A Starfield NIF names a .mat instead of a texture or a colour, and
        // the same layer graph the cell-model path walks gives the real albedo
        // map and paint tint. shape.texture stays empty on these files, so
        // without this the model draws flat grey. A painted material has no
        // albedo, only the tint, and an alpha-only decal carries only a mask.
        shapeAlphaMaskPaths.append(QString());
        shapeRoughnessPaths.append(QString());
        shapeMetalnessPaths.append(QString());
        if (!shape.materialPath.isEmpty() && !bgsmMaterial && !mDataDir.isEmpty()) {
            const QColor tint = MatFile::baseTint(shape.materialPath, mDataDir);
            if (tint.isValid()) {
                shapeBaseColors.last() = tint;
            }
            const QString albedo = MatFile::colorTexture(shape.materialPath, mDataDir);
            if (!albedo.isEmpty()) {
                shapeTexturePaths.last() = albedo;
            }
            const QString mask = MatFile::opacityTexture(shape.materialPath, mDataDir);
            if (!mask.isEmpty())
                shapeAlphaMaskPaths.last() = mask;
            const QString rough = MatFile::roughnessTexture(shape.materialPath, mDataDir);
            if (!rough.isEmpty())
                shapeRoughnessPaths.last() = rough;
            const QString metal = MatFile::metalnessTexture(shape.materialPath, mDataDir);
            if (!metal.isEmpty())
                shapeMetalnessPaths.last() = metal;
        }
        shapeAlphaModes.append(static_cast<int>(shape.alphaMode));
        shapeOpacity.append(shape.baseColor.a);
        shapeSpecularColors.append(QVector3D(shape.specularColor.r, shape.specularColor.g, shape.specularColor.b));
        shapeSpecularExponents.append(shape.specularExponent);
        shapeEmissionColors.append(QVector3D(shape.emissionColor.r, shape.emissionColor.g, shape.emissionColor.b));

        if (shape.vertices.isEmpty()) {
            shapeBounds.append({QVector3D(0, 0, 0), QVector3D(0, 0, 0)});
        } else {
            float minX = shape.vertices[0].x, minY = shape.vertices[0].y, minZ = shape.vertices[0].z;
            float maxX = minX, maxY = minY, maxZ = minZ;
            for (const auto& v : shape.vertices) {
                if (v.x < minX) minX = v.x;
                if (v.y < minY) minY = v.y;
                if (v.z < minZ) minZ = v.z;
                if (v.x > maxX) maxX = v.x;
                if (v.y > maxY) maxY = v.y;
                if (v.z > maxZ) maxZ = v.z;
            }
            shapeBounds.append({QVector3D(minX, minY, minZ), QVector3D(maxX, maxY, maxZ)});
        }
    }

    for (int ci = 0; ci < node->children.size(); ++ci) {
        auto child = node->children[ci];

        // LOD nodes: only render highest-detail level (first child) in editor
        if (node->isLODNode && ci > 0) {
            continue;
        }

        buildMeshFromNode(child, cumulativeTransform);
    }
}

void NifViewportWidget::ensureDefaultTexture()
{
    if (defaultTexture && defaultTexture->isCreated()) return;
    QImage img(2, 2, QImage::Format_RGBA8888);
    img.fill(QColor(255, 255, 255));
    defaultTexture = new QOpenGLTexture(img);
    applyFilterToTexture(*defaultTexture);
}

void NifViewportWidget::ensureTexture(int index, const QString& path)
{
    ensureTextureIn(shapeTextures, index, path);
}

void NifViewportWidget::ensureTextureIn(QVector<QOpenGLTexture*>& cache,
                                       int index, const QString& path)
{
    while (cache.size() <= index) {
        cache.append(nullptr);
    }
    if (cache[index]) return;

    const QString resolvedPath = resolveNifTexture(path, mDataDir, nifFileDir);
    QImage img;
    if (!resolvedPath.isEmpty()) {
        img = loadTextureImage(resolvedPath);
    }
    if (img.isNull()) {
        LOG_WARNING(QString("Failed to load texture: %1").arg(path));
        return;
    }
    auto* tex = new QOpenGLTexture(img);
    applyFilterToTexture(*tex);
    cache[index] = tex;
    LOG_INFO(QString("Loaded texture: %1").arg(path));
}

void NifViewportWidget::applyFilterToTexture(QOpenGLTexture& tex)
{
    switch (currentFilter) {
    case TexFilter::Nearest:
        tex.setMinificationFilter(QOpenGLTexture::Nearest);
        tex.setMagnificationFilter(QOpenGLTexture::Nearest);
        break;
    case TexFilter::Mipmap:
        tex.setMinificationFilter(QOpenGLTexture::LinearMipMapLinear);
        tex.setMagnificationFilter(QOpenGLTexture::Linear);
        break;
    case TexFilter::Linear:
    default:
        tex.setMinificationFilter(QOpenGLTexture::Linear);
        tex.setMagnificationFilter(QOpenGLTexture::Linear);
        break;
    }
}

void NifViewportWidget::onFilterChanged(int index)
{
    auto* filterCombo = findChild<QComboBox*>("filterCombo");
    if (!filterCombo) return;

    switch (index) {
    case 0: currentFilter = TexFilter::Linear; break;
    case 1: currentFilter = TexFilter::Nearest; break;
    case 2: currentFilter = TexFilter::Mipmap; break;
    default: return;
    }

    m_filterDirty = true;   // texture rebuild happens in renderMesh (paint time)
    glWidget->update();
}

void NifViewportWidget::renderMesh()
{
    if (!meshBuilt || vertices.isEmpty() || indices.isEmpty()) {
        return;
    }

    if (animState && animState->state() != NifAnimationState::Stopped) {
        applyAnimationFrame();
    }
    if (m_filterDirty) {
        clearTextures();          // destroyed here, while paint's context is current
        m_filterDirty = false;    // renderMesh recreates lazily below
    }

    ensureDefaultTexture();

    shaderProgram->bind();

    if (m_meshDirty) {
    // 28 floats/vertex: position(3) normal(3) uv(2) color(4) +
    // boneIdx0(4) boneW0(4) boneIdx1(4) boneW1(4). Bone attributes are zero
    // for rigid vertices (uSkinned is false, so they are ignored).
    constexpr int kFloatsPerVertex = 28;
    QVector<int> gpuShapeOfVertex(vertices.size(), -1);
    if (gpuSkinning) {
        for (int s = 0; s < shapeVertexRanges.size(); ++s) {
            if (!gpuSkinnable(s)) continue;
            const int off = shapeVertexRanges[s].first;
            const int cnt = shapeVertexRanges[s].second;
            for (int lv = 0; lv < cnt; ++lv) {
                const int gi = off + lv;
                if (gi >= 0 && gi < gpuShapeOfVertex.size())
                    gpuShapeOfVertex[gi] = s;
            }
        }
    }

    QVector<float> interleaved(vertices.size() * kFloatsPerVertex, 0.0f);
    for (int i = 0; i < vertices.size(); ++i) {
        const bool gpu = gpuShapeOfVertex[i] >= 0;
        const QVector3D& p = (gpu && i < restVertices.size()) ? restVertices[i] : vertices[i];
        const QVector3D& n = gpu
            ? (i < restNormals.size() ? restNormals[i] : QVector3D(0.0f, 1.0f, 0.0f))
            : (i < normals.size() ? normals[i] : QVector3D(0.0f, 1.0f, 0.0f));
        const QVector2D& t = (i < uvs.size()) ? uvs[i] : QVector2D(0.0f, 0.0f);
        const QColor& c = shapeBaseColors.value(i, QColor(255, 255, 255, 255));
        float* d = interleaved.data() + static_cast<qint64>(i) * kFloatsPerVertex;
        d[0] = p.x(); d[1] = p.y(); d[2] = p.z();
        d[3] = n.x(); d[4] = n.y(); d[5] = n.z();
        d[6] = t.x(); d[7] = t.y();
        d[8] = static_cast<float>(c.redF());
        d[9] = static_cast<float>(c.greenF());
        d[10] = static_cast<float>(c.blueF());
        d[11] = static_cast<float>(c.alphaF());
    }

    // Pack up to 8 normalized bone influences per GPU-skinned vertex.
    for (int s = 0; s < shapeVertexRanges.size(); ++s) {
        if (!gpuSkinning || !gpuSkinnable(s)) continue;
        const int off = shapeVertexRanges[s].first;
        const int cnt = shapeVertexRanges[s].second;
        QVector<Nif::SkinVertexWeight> raw;
        raw.reserve(shapeSkinWeights[s].size());
        for (const ShapeSkinWeight& w : shapeSkinWeights[s]) {
            if (w.localVertex < 0 || w.localVertex >= cnt || w.weight <= 0.0f) continue;
            Nif::SkinVertexWeight sw;
            sw.vertex = static_cast<quint32>(w.localVertex);
            sw.bone = static_cast<quint32>(w.bone);
            sw.weight = w.weight;
            raw.append(sw);
        }
        QVector<Nif::GpuSkinInfluence> influences;
        Nif::packGpuSkinInfluences(cnt, raw.constData(), raw.size(),
                                   shapeSkinBones[s].size(), influences);
        for (int lv = 0; lv < cnt; ++lv) {
            const int gi = off + lv;
            if (gi < 0 || gi >= vertices.size()) continue;
            float* d = interleaved.data() + static_cast<qint64>(gi) * kFloatsPerVertex;
            for (int k = 0; k < 4; ++k) {
                d[12 + k] = influences[lv].indices[k];
                d[16 + k] = influences[lv].weights[k];
                d[20 + k] = influences[lv].indices[4 + k];
                d[24 + k] = influences[lv].weights[4 + k];
            }
        }
    }

    vao.bind();
    vbo.bind();
    vbo.allocate(interleaved.constData(), interleaved.size() * sizeof(float));

    const int stride = kFloatsPerVertex * sizeof(float);
    shaderProgram->setAttributeBuffer(0, GL_FLOAT, 0, 3, stride);
    shaderProgram->enableAttributeArray(0);
    shaderProgram->setAttributeBuffer(1, GL_FLOAT, 3 * sizeof(float), 3, stride);
    shaderProgram->enableAttributeArray(1);
    shaderProgram->setAttributeBuffer(2, GL_FLOAT, 6 * sizeof(float), 2, stride);
    shaderProgram->enableAttributeArray(2);
    shaderProgram->setAttributeBuffer(3, GL_FLOAT, 8 * sizeof(float), 4, stride);
    shaderProgram->enableAttributeArray(3);
    shaderProgram->setAttributeBuffer(4, GL_FLOAT, 12 * sizeof(float), 4, stride);
    shaderProgram->enableAttributeArray(4);
    shaderProgram->setAttributeBuffer(5, GL_FLOAT, 16 * sizeof(float), 4, stride);
    shaderProgram->enableAttributeArray(5);
    shaderProgram->setAttributeBuffer(6, GL_FLOAT, 20 * sizeof(float), 4, stride);
    shaderProgram->enableAttributeArray(6);
    shaderProgram->setAttributeBuffer(7, GL_FLOAT, 24 * sizeof(float), 4, stride);
    shaderProgram->enableAttributeArray(7);

    ibo.bind();
    ibo.allocate(indices.constData(), indices.size() * sizeof(unsigned int));
    m_meshDirty = false;
    }

    vao.bind();
    vbo.bind();
    ibo.bind();

    const gizmo::ViewTransform t = currentViewTransform();

    shaderProgram->setUniformValue("mModel", t.model);
    shaderProgram->setUniformValue("mView", t.view);
    shaderProgram->setUniformValue("mProjection", t.proj);
    shaderProgram->setUniformValue("lightDir", mLightDir);
    shaderProgram->setUniformValue("lightColor", mLightColor);
    shaderProgram->setUniformValue("ambientStrength", mDefaultLighting ? 0.45f : mAmbientStrength);
    shaderProgram->setUniformValue("shininess", 32.0f);
    shaderProgram->setUniformValue("tex", 0);
    // This path never uploads a mask, so the discard must stay off here; the
    // uniform is set per shape below and would otherwise keep the last value.
    shaderProgram->setUniformValue("alphaTex", 1);
    shaderProgram->setUniformValue("useAlphaMask", false);
    shaderProgram->setUniformValue("roughnessTex", 2);
    shaderProgram->setUniformValue("metalnessTex", 3);
    shaderProgram->setUniformValue("useRoughnessTex", false);
    shaderProgram->setUniformValue("useMetalnessTex", false);

    if (wireframeMode) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glLineWidth(1.0f);
    }

    for (int s = 0; s < shapeIndexRanges.size(); ++s) {
        QColor col = (s < shapeBaseColors.size())
                               ? shapeBaseColors[s]
                               : QColor(180, 180, 200);

        bool isSelectedShape = (s == selectedShape && highlightEnabled);
        bool isNodeShape = (selectedNode && s < shapeOwnerNode.size() && shapeOwnerNode[s] == selectedNode);
        bool isHighlighted = isSelectedShape || isNodeShape;

        QColor renderCol = isHighlighted ? QColor(255, 255, 100) : col;

        shaderProgram->setUniformValue("objectColor",
                                       QVector3D(renderCol.redF(), renderCol.greenF(), renderCol.blueF()));

        const QString texPath = (s < shapeTexturePaths.size()) ? shapeTexturePaths[s] : QString();
        QOpenGLTexture* tex = nullptr;
        if (!texPath.isEmpty()) {
            ensureTexture(s, texPath);
            tex = (s < shapeTextures.size()) ? shapeTextures[s] : nullptr;
        }

        if (tex && tex->isCreated()) {
            tex->bind(0);
            shaderProgram->setUniformValue("useTexture", true);
        } else {
            defaultTexture->bind(0);
            shaderProgram->setUniformValue("useTexture", false);
        }

        // An alpha-only decal has no colour of its own: sampling its mask and
        // discarding the transparent half keeps the surface it decals on top
        // of visible instead of covering it with an opaque block.
        const QString maskPath = (s < shapeAlphaMaskPaths.size())
                                     ? shapeAlphaMaskPaths[s] : QString();
        QOpenGLTexture* maskTex = nullptr;
        if (!maskPath.isEmpty()) {
            ensureTextureIn(shapeMaskTextures, s, maskPath);
            maskTex = (s < shapeMaskTextures.size()) ? shapeMaskTextures[s] : nullptr;
        }
        if (maskTex) maskTex->bind(1);
        shaderProgram->setUniformValue("useAlphaMask", maskTex != nullptr);

        const QString roughPath = (s < shapeRoughnessPaths.size())
                                      ? shapeRoughnessPaths[s] : QString();
        QOpenGLTexture* roughTex = nullptr;
        if (!roughPath.isEmpty()) {
            ensureTextureIn(shapeRoughnessTextures, s, roughPath);
            roughTex = (s < shapeRoughnessTextures.size()) ? shapeRoughnessTextures[s] : nullptr;
        }
        if (roughTex) roughTex->bind(2);
        shaderProgram->setUniformValue("useRoughnessTex", roughTex != nullptr);

        const QString metalPath = (s < shapeMetalnessPaths.size())
                                      ? shapeMetalnessPaths[s] : QString();
        QOpenGLTexture* metalTex = nullptr;
        if (!metalPath.isEmpty()) {
            ensureTextureIn(shapeMetalnessTextures, s, metalPath);
            metalTex = (s < shapeMetalnessTextures.size()) ? shapeMetalnessTextures[s] : nullptr;
        }
        if (metalTex) metalTex->bind(3);
        shaderProgram->setUniformValue("useMetalnessTex", metalTex != nullptr);

        if (isHighlighted) {
            shaderProgram->setUniformValue("emissionColor", QVector3D(0.3f, 0.3f, 0.1f));
            shaderProgram->setUniformValue("specularStrength", 2.0f);
            shaderProgram->setUniformValue("specularColor", QVector3D(1.0f, 1.0f, 1.0f));
            shaderProgram->setUniformValue("shininess", 64.0f);
        } else {
            QVector3D em = shapeEmissionColors.value(s, QVector3D(0.0f, 0.0f, 0.0f));
            shaderProgram->setUniformValue("emissionColor", em);
            shaderProgram->setUniformValue("specularStrength", 1.0f);
            QVector3D spec = shapeSpecularColors.value(s, QVector3D(0.0f, 0.0f, 0.0f));
            shaderProgram->setUniformValue("specularColor", spec);
            shaderProgram->setUniformValue("shininess", shapeSpecularExponents.value(s, 32.0f));
        }

        int alphaMode = shapeAlphaModes.value(s, 0);
        switch (alphaMode) {
        case 0: // None
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case 1: // Blend
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case 2: // Additive
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            break;
        case 3: // Multiply
            glBlendFunc(GL_DST_COLOR, GL_ZERO);
            break;
        }

        shaderProgram->setUniformValue("opacity", shapeOpacity.value(s, 1.0f));

        // GPU skinning: upload this shape's bone palettes and switch the
        // vertex shader into skinned mode (rest vertices are in the VBO).
        const bool gpuSkinned = gpuSkinning && s < shapeSkinPalettes.size()
            && !shapeSkinPalettes[s].isEmpty();
        if (gpuSkinned) {
            const QVector<QMatrix4x4>& pal = shapeSkinPalettes[s];
            shaderProgram->setUniformValue("uSkinned", true);
            shaderProgram->setUniformValueArray(
                "uBones", pal.constData(), pal.size());
        } else {
            shaderProgram->setUniformValue("uSkinned", false);
        }

        const int start = shapeIndexRanges[s].first;
        const int count = shapeIndexRanges[s].second - shapeIndexRanges[s].first;
        glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT,
                       reinterpret_cast<void*>(
                           static_cast<quintptr>(start * sizeof(unsigned int))));

        if (isHighlighted) {
            glEnable(GL_POLYGON_OFFSET_LINE);
            glPolygonOffset(-0.5f, -1.0f);
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            glLineWidth(2.0f);
            shaderProgram->setUniformValue("useTexture", false);
            shaderProgram->setUniformValue("objectColor", QVector3D(1.0f, 0.5f, 0.0f));
            shaderProgram->setUniformValue("emissionColor", QVector3D(0.5f, 0.2f, 0.0f));
            glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT,
                           reinterpret_cast<void*>(
                               static_cast<quintptr>(start * sizeof(unsigned int))));
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            glDisable(GL_POLYGON_OFFSET_LINE);
        }

    }

    if (wireframeMode) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }

    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    ibo.release();
    vbo.release();
    vao.release();
    shaderProgram->release();

    const QMatrix4x4 modelView = t.modelView();
    const QMatrix4x4 mvp = t.proj * modelView;

    if (navmeshEnabled) {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(0.0f, 1.0f);
        // 1. Semi-transparent green/blue faces for reachable triangles
        if (!navmeshTriangles.isEmpty()) {
            if (m_navmeshVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshTriangles.size());
                for (int i = 0; i < navmeshTriangles.size(); ++i) {
                    // CK style: alternating subtle green/blue hue
                    int triIdx = i / 3;
                    QVector3D col = (triIdx % 2 == 0) ? QVector3D(0.0f, 0.9f, 0.46f) : QVector3D(0.0f, 0.6f, 1.0f);
                    verts.append({navmeshTriangles[i], col});
                }
                m_navmeshVBO.alpha = 0.55f;
                m_navmeshVBO.build(verts, GL_TRIANGLES);
            }
            m_navmeshVBO.draw(m_overlayShader, mvp);
        }

        // 2. Disconnected island faces highlighted in bright red (#FF2222)
        if (!navmeshDisconnectedFaces.isEmpty()) {
            if (m_navmeshDisconnectedVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshDisconnectedFaces.size());
                for (const auto& v : navmeshDisconnectedFaces) {
                    verts.append({v, QVector3D(1.0f, 0.15f, 0.15f)});
                }
                m_navmeshDisconnectedVBO.build(verts, GL_TRIANGLES);
            }
            m_navmeshDisconnectedVBO.draw(m_overlayShader, mvp);
        }

        // 3. Highlighted active triangle (Orange #FF8000)
        if (mHighlightedTriangle >= 0 && mHighlightedTriangle * 3 + 2 < navmeshTriangles.size()) {
            if (m_highlightTriVBO.dirty) {
                int t = mHighlightedTriangle * 3;
                QVector<OverlayVertex> verts;
                verts.append({navmeshTriangles[t], QVector3D(1.0f, 0.5f, 0.0f)});
                verts.append({navmeshTriangles[t+1], QVector3D(1.0f, 0.5f, 0.0f)});
                verts.append({navmeshTriangles[t+2], QVector3D(1.0f, 0.5f, 0.0f)});
                m_highlightTriVBO.build(verts, GL_TRIANGLES);
            }
            m_highlightTriVBO.draw(m_overlayShader, mvp);
        }

        glDisable(GL_POLYGON_OFFSET_FILL);

        // 4. Edges rendering (Regular: dark blue/green, Cover: gold #FFD700, Portal: purple #AA00FF, Water: cyan #00FFFF)
        glLineWidth(2.0f);
        if (!navmeshRegularEdges.isEmpty()) {
            if (m_navmeshEdgesVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshRegularEdges.size());
                for (const auto& v : navmeshRegularEdges) {
                    verts.append({v, QVector3D(0.1f, 0.2f, 0.4f)});
                }
                m_navmeshEdgesVBO.build(verts, GL_LINES);
            }
            m_navmeshEdgesVBO.draw(m_overlayShader, mvp);
        }
        if (!navmeshCoverEdges.isEmpty()) {
            if (m_navmeshCoverEdgesVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshCoverEdges.size());
                for (const auto& v : navmeshCoverEdges) {
                    verts.append({v, QVector3D(1.0f, 0.84f, 0.0f)});
                }
                m_navmeshCoverEdgesVBO.build(verts, GL_LINES);
            }
            m_navmeshCoverEdgesVBO.draw(m_overlayShader, mvp);
        }
        if (!navmeshPortalEdges.isEmpty()) {
            if (m_navmeshPortalEdgesVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshPortalEdges.size());
                for (const auto& v : navmeshPortalEdges) {
                    verts.append({v, QVector3D(0.7f, 0.0f, 1.0f)});
                }
                m_navmeshPortalEdgesVBO.build(verts, GL_LINES);
            }
            m_navmeshPortalEdgesVBO.draw(m_overlayShader, mvp);
        }
        if (!navmeshWaterEdges.isEmpty()) {
            if (m_navmeshWaterEdgesVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshWaterEdges.size());
                for (const auto& v : navmeshWaterEdges) {
                    verts.append({v, QVector3D(0.0f, 1.0f, 1.0f)});
                }
                m_navmeshWaterEdgesVBO.build(verts, GL_LINES);
            }
            m_navmeshWaterEdgesVBO.draw(m_overlayShader, mvp);
        }
        glLineWidth(1.0f);

        // 5. Vertices rendering (yellow points, or green/white)
        if (!navmeshVertices.isEmpty()) {
            if (m_navmeshVerticesVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(navmeshVertices.size());
                for (int i = 0; i < navmeshVertices.size(); ++i) {
                    QVector3D col = (i == mSelectedNavmeshVertex) ? QVector3D(1.0f, 0.0f, 0.0f) : QVector3D(1.0f, 1.0f, 0.2f);
                    verts.append({navmeshVertices[i], col});
                }
                m_navmeshVerticesVBO.build(verts, GL_POINTS);
            }
            glPointSize(6.0f);
            m_navmeshVerticesVBO.draw(m_overlayShader, mvp);
            glPointSize(1.0f);
        }

        // 6. Placed NPC spawn point preview markers (cross + vertical post)
        if (!m_npcSpawnMarkers.isEmpty()) {
            if (m_npcSpawnVBO.dirty) {
                QVector<OverlayVertex> verts;
                verts.reserve(m_npcSpawnMarkers.size() * 6);
                const QVector3D col(1.0f, 0.22f, 0.86f);
                for (const QVector3D& p : m_npcSpawnMarkers) {
                    verts.append({p + QVector3D(-96.0f, 0.0f, 16.0f), col});
                    verts.append({p + QVector3D(96.0f, 0.0f, 16.0f), col});
                    verts.append({p + QVector3D(0.0f, -96.0f, 16.0f), col});
                    verts.append({p + QVector3D(0.0f, 96.0f, 16.0f), col});
                    verts.append({p + QVector3D(0.0f, 0.0f, 16.0f), col});
                    verts.append({p + QVector3D(0.0f, 0.0f, 192.0f), col});
                }
                m_npcSpawnVBO.alpha = 1.0f;
                m_npcSpawnVBO.build(verts, GL_LINES);
            }
            glLineWidth(2.0f);
            m_npcSpawnVBO.draw(m_overlayShader, mvp);
            glLineWidth(1.0f);
        }

        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glEnable(GL_DEPTH_TEST);
    }
    if (pathEnabled && pathWaypoints.size() >= 2) {
        if (m_pathVBO.dirty) {
            QVector<OverlayVertex> verts;
            verts.reserve(pathWaypoints.size());
            for (const auto& v : pathWaypoints) {
                verts.append({v, QVector3D(1.0f, 1.0f, 0.0f)});
            }
            m_pathVBO.build(verts, GL_LINE_STRIP);
        }

        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glDisable(GL_DEPTH_TEST);
        glLineWidth(3.0f);

        m_pathVBO.draw(m_overlayShader, mvp);

        glLineWidth(1.0f);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glEnable(GL_DEPTH_TEST);
    }

}
void NifViewportWidget::paintGlScene()
{
    // Runs inside ViewportGL::paintGL, so the context is already current. The
    // parent no longer paints a GL scene.
    if (!glWidget)
        return;

    if (!shaderProgram || !shaderProgram->isLinked())
        setupOpenGL();   // retry while the context is current


    const gizmo::ViewTransform t = currentViewTransform();
    const QMatrix4x4 model = t.model;
    const QMatrix4x4 view = t.view;
    const QMatrix4x4 proj = t.proj;
    const QMatrix4x4 modelView = t.modelView();
    const QMatrix4x4 mvp = proj * modelView;

    vao.bind();
    const QColor clearCol = (m_skyEnabled && !mDefaultLighting) ? mSkyColor : QColor(42, 46, 54);
    glClearColor(clearCol.redF(), clearCol.greenF(), clearCol.blueF(), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (!shaderProgram || !shaderProgram->isLinked()) {
        // Present the frame with a readable diagnostic; never leave a black FBO
        // as the only failure signal.
        vao.release();
        m_lastRenderError = shaderProgram ? shaderProgram->log()
                                         : QStringLiteral("no mesh shader program");
        LOG_ERROR(QString("Renderer error: %1").arg(m_lastRenderError));
        if (m_coordLabel)
            m_coordLabel->setText(tr("Render error: %1").arg(m_lastRenderError));
        QPainter painter(glWidget);
        painter.setPen(QColor(255, 60, 60));
        painter.drawText(8, 18, tr("Renderer error: %1").arg(m_lastRenderError));
        glWidget->doneCurrent();
        return;
    }
    // Upload loaded cell models here, while this viewport's context is current.
    if (m_flushCellModels) {
        flushCellModelCache();
        m_flushCellModels = false;
    }
    for (auto it = m_cellModelCache.begin(); it != m_cellModelCache.end(); ++it) {
        CellModel* model = it.value();
        if (model && model->loaded && !model->gpuReady)
            uploadCellModelGpu(*model, model->nifDir);
    }
    // Handlers only stage CPU vertices; the GL objects themselves are created or
    // freed here, where this viewport's context is current.
    auto takePending = [](OverlayVBO& vbo) {
        if (!vbo.dirty) return;
        if (vbo.pending.isEmpty()) {
            vbo.clear();          // hide/clear request, now safe to free
            return;
        }
        vbo.build(vbo.pending, vbo.primitiveMode);
        vbo.pending.clear();
    };
    auto takePendingTerrain = [](TerrainMeshVBO& vbo) {
        if (!vbo.dirty) return;
        if (vbo.pending.isEmpty()) {
            vbo.clear();
            return;
        }
        vbo.build(vbo.pending);
        vbo.pending.clear();
    };
    takePendingTerrain(m_terrainMeshVBO);
    takePending(m_primitiveVBO);
    takePending(m_terrainSolidVBO);
    takePending(m_terrainWireVBO);
    takePending(m_waterSolidVBO);
    takePending(m_tracerVBO);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    renderMesh();

    drawNodeAxis(mvp);

    if (boundsEnabled && !shapeBounds.isEmpty()) {
        if (m_bboxVBO.dirty) {
            QVector<OverlayVertex> verts;
            const QVector3D bboxColor(0.2f, 0.8f, 0.2f);
            for (int s = 0; s < shapeBounds.size(); ++s) {
                if (selectedShape >= 0 && highlightEnabled && s != selectedShape) continue;

                const QVector3D& bmin = shapeBounds[s].first;
                const QVector3D& bmax = shapeBounds[s].second;

                // Bottom face
                verts.append({QVector3D(bmin.x(), bmin.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmin.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmin.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmin.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmin.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmin.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmin.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmin.y(), bmin.z()), bboxColor});
                // Top face
                verts.append({QVector3D(bmin.x(), bmax.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmax.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmax.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmax.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmax.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmax.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmax.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmax.y(), bmin.z()), bboxColor});
                // Vertical edges
                verts.append({QVector3D(bmin.x(), bmin.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmax.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmin.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmax.y(), bmin.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmin.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmax.x(), bmax.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmin.y(), bmax.z()), bboxColor});
                verts.append({QVector3D(bmin.x(), bmax.y(), bmax.z()), bboxColor});
            }
            m_bboxVBO.build(verts, GL_LINES);
        }

        m_bboxVBO.draw(m_overlayShader, mvp);
    }

    if (collisionEnabled && nifParser && nifParser->getRoot()
        && !nifParser->getRoot()->collisionShapes.isEmpty()) {
        if (m_collisionVBO.dirty) {
            QVector<QVector3D> rawVerts;
            for (const auto& cs : nifParser->getRoot()->collisionShapes) {
                QVector3D cCenter(cs.center.x, cs.center.y, cs.center.z);
                switch (cs.type) {
                case Nif::CollisionShape::Sphere: {
                    const float phi = (1.0f + sqrtf(5.0f)) / 2.0f;
                    QVector3D iv[12] = {
                        QVector3D( 0,  1,  phi).normalized(),
                        QVector3D( 0,  1, -phi).normalized(),
                        QVector3D( 0, -1,  phi).normalized(),
                        QVector3D( 0, -1, -phi).normalized(),
                        QVector3D( 1,  phi,  0).normalized(),
                        QVector3D(-1,  phi,  0).normalized(),
                        QVector3D( 1, -phi,  0).normalized(),
                        QVector3D(-1, -phi,  0).normalized(),
                        QVector3D( phi,  0,  1).normalized(),
                        QVector3D( phi,  0, -1).normalized(),
                        QVector3D(-phi,  0,  1).normalized(),
                        QVector3D(-phi,  0, -1).normalized()
                    };
                    static const int edges[60] = {
                        0,2,  0,4,  0,5,  0,8,  0,10,
                        1,3,  1,4,  1,5,  1,9,  1,11,
                        2,6,  2,7,  2,8,  2,10,
                        3,6,  3,7,  3,9,  3,11,
                        4,5,  4,8,  4,9,
                        5,10, 5,11,
                        6,7,  6,8,  6,9,
                        7,10, 7,11,
                        8,9,
                        10,11
                    };
                    for (int e = 0; e < 30; ++e) {
                        int i0 = edges[e * 2];
                        int i1 = edges[e * 2 + 1];
                        rawVerts.append(cCenter + iv[i0] * cs.radius);
                        rawVerts.append(cCenter + iv[i1] * cs.radius);
                    }
                    break;
                }
                case Nif::CollisionShape::Box: {
                    QVector3D ext(cs.extents.x, cs.extents.y, cs.extents.z);
                    QVector3D corners[8] = {
                        cCenter + QVector3D(-ext.x(), -ext.y(), -ext.z()),
                        cCenter + QVector3D( ext.x(), -ext.y(), -ext.z()),
                        cCenter + QVector3D( ext.x(),  ext.y(), -ext.z()),
                        cCenter + QVector3D(-ext.x(),  ext.y(), -ext.z()),
                        cCenter + QVector3D(-ext.x(), -ext.y(),  ext.z()),
                        cCenter + QVector3D( ext.x(), -ext.y(),  ext.z()),
                        cCenter + QVector3D( ext.x(),  ext.y(),  ext.z()),
                        cCenter + QVector3D(-ext.x(),  ext.y(),  ext.z())
                    };
                    static const int boxEdges[24] = {
                        0,1, 1,2, 2,3, 3,0,
                        4,5, 5,6, 6,7, 7,4,
                        0,4, 1,5, 2,6, 3,7
                    };
                    for (int e = 0; e < 12; ++e) {
                        rawVerts.append(corners[boxEdges[e * 2]]);
                        rawVerts.append(corners[boxEdges[e * 2 + 1]]);
                    }
                    break;
                }
                case Nif::CollisionShape::Capsule: {
                    float halfH = cs.extents.y * 0.5f;
                    float r = cs.radius;
                    const int seg = 16;
                    QVector3D topCenter = cCenter + QVector3D(0, halfH, 0);
                    QVector3D botCenter = cCenter + QVector3D(0, -halfH, 0);
                    rawVerts.append(topCenter + QVector3D(r, 0, 0));
                    rawVerts.append(botCenter + QVector3D(r, 0, 0));
                    rawVerts.append(topCenter + QVector3D(-r, 0, 0));
                    rawVerts.append(botCenter + QVector3D(-r, 0, 0));
                    rawVerts.append(topCenter + QVector3D(0, 0, r));
                    rawVerts.append(botCenter + QVector3D(0, 0, r));
                    rawVerts.append(topCenter + QVector3D(0, 0, -r));
                    rawVerts.append(botCenter + QVector3D(0, 0, -r));
                    for (int i = 0; i < seg; ++i) {
                        float a0 = (float)i / seg * 2.0f * 3.14159265f;
                        float a1 = (float)(i + 1) / seg * 2.0f * 3.14159265f;
                        rawVerts.append(topCenter + QVector3D(cosf(a0) * r, 0, sinf(a0) * r));
                        rawVerts.append(topCenter + QVector3D(cosf(a1) * r, 0, sinf(a1) * r));
                    }
                    for (int i = 0; i < seg; ++i) {
                        float a0 = (float)i / seg * 2.0f * 3.14159265f;
                        float a1 = (float)(i + 1) / seg * 2.0f * 3.14159265f;
                        rawVerts.append(botCenter + QVector3D(cosf(a0) * r, 0, sinf(a0) * r));
                        rawVerts.append(botCenter + QVector3D(cosf(a1) * r, 0, sinf(a1) * r));
                    }
                    for (int i = 0; i < seg; ++i) {
                        float a0 = (float)i / seg * 2.0f * 3.14159265f;
                        float a1 = (float)(i + 1) / seg * 2.0f * 3.14159265f;
                        rawVerts.append(topCenter + QVector3D(cosf(a0) * r, 0, sinf(a0) * r));
                        rawVerts.append(botCenter + QVector3D(cosf(a0) * r, 0, sinf(a0) * r));
                        rawVerts.append(topCenter + QVector3D(cosf(a1) * r, 0, sinf(a1) * r));
                        rawVerts.append(botCenter + QVector3D(cosf(a1) * r, 0, sinf(a1) * r));
                    }
                    break;
                }
                }
            }
            QVector<OverlayVertex> verts;
            verts.reserve(rawVerts.size());
            for (const auto& v : rawVerts) {
                verts.append({v, QVector3D(1.0f, 0.6f, 0.0f)});
            }
            m_collisionVBO.build(verts, GL_LINES);
        }

        glDisable(GL_DEPTH_TEST);
        glLineWidth(1.0f);

        m_collisionVBO.draw(m_overlayShader, mvp);

        glLineWidth(1.0f);
        glEnable(GL_DEPTH_TEST);
    }

    if (gridEnabled || axisEnabled) {
        glDisable(GL_DEPTH_TEST);

        if (gridEnabled) {
            if (m_gridVBO.dirty) {
                QVector<OverlayVertex> verts;
                for (int i = -5; i <= 5; i++) {
                    verts.append({QVector3D(-5.0f, mGridHeight, static_cast<float>(i)), QVector3D(0.3f, 0.3f, 0.3f)});
                    verts.append({QVector3D(5.0f, mGridHeight, static_cast<float>(i)), QVector3D(0.3f, 0.3f, 0.3f)});
                    verts.append({QVector3D(static_cast<float>(i), mGridHeight, -5.0f), QVector3D(0.3f, 0.3f, 0.3f)});
                    verts.append({QVector3D(static_cast<float>(i), mGridHeight, 5.0f), QVector3D(0.3f, 0.3f, 0.3f)});
                }
                m_gridVBO.build(verts, GL_LINES);
            }

            m_gridVBO.draw(m_overlayShader, mvp);
        }

        if (axisEnabled) {
            if (m_axisVBO_R.dirty) {
                QVector<OverlayVertex> v;
                v.append({QVector3D(0, 0, 0), QVector3D(1.0f, 0.0f, 0.0f)});
                v.append({QVector3D(5, 0, 0), QVector3D(1.0f, 0.0f, 0.0f)});
                m_axisVBO_R.build(v, GL_LINES);
            }
            if (m_axisVBO_G.dirty) {
                QVector<OverlayVertex> v;
                v.append({QVector3D(0, 0, 0), QVector3D(0.0f, 1.0f, 0.0f)});
                v.append({QVector3D(0, 5, 0), QVector3D(0.0f, 1.0f, 0.0f)});
                m_axisVBO_G.build(v, GL_LINES);
            }
            if (m_axisVBO_B.dirty) {
                QVector<OverlayVertex> v;
                v.append({QVector3D(0, 0, 0), QVector3D(0.0f, 0.0f, 1.0f)});
                v.append({QVector3D(0, 0, 5), QVector3D(0.0f, 0.0f, 1.0f)});
                m_axisVBO_B.build(v, GL_LINES);
            }

            glLineWidth(2.0f);

            m_axisVBO_R.draw(m_overlayShader, mvp);
            m_axisVBO_G.draw(m_overlayShader, mvp);
            m_axisVBO_B.draw(m_overlayShader, mvp);

            glLineWidth(1.0f);
        }

        glEnable(GL_DEPTH_TEST);
    }

    if (m_pivotVisible) {
        if (m_pivotVBO.dirty) {
            m_pivotVBO.build(m_pivotVerts, GL_LINES);
        }
        glDisable(GL_DEPTH_TEST);
        glLineWidth(2.0f);
        m_pivotVBO.draw(m_overlayShader, mvp);
        glLineWidth(1.0f);
        glEnable(GL_DEPTH_TEST);
    }

    if (cellGridEnabled) {
        if (m_cellGridVBO.dirty) {
            QVector<OverlayVertex> verts;
            const float cellHalf = 2048.0f;
            const float subDiv = 512.0f;
            const QVector3D gridColor(1.0f, 1.0f, 1.0f);

            QVector3D corners[4] = {
                QVector3D(cellOrigin.x() - cellHalf, 0.0f, cellOrigin.z() - cellHalf),
                QVector3D(cellOrigin.x() + cellHalf, 0.0f, cellOrigin.z() - cellHalf),
                QVector3D(cellOrigin.x() + cellHalf, 0.0f, cellOrigin.z() + cellHalf),
                QVector3D(cellOrigin.x() - cellHalf, 0.0f, cellOrigin.z() + cellHalf)
            };

            for (int i = 0; i < 4; ++i) {
                int j = (i + 1) % 4;
                verts.append({corners[i], gridColor});
                verts.append({corners[j], gridColor});
            }

            for (float d = subDiv; d < cellHalf; d += subDiv) {
                verts.append({QVector3D(cellOrigin.x() - cellHalf, 0.0f, cellOrigin.z() - d), gridColor});
                verts.append({QVector3D(cellOrigin.x() + cellHalf, 0.0f, cellOrigin.z() - d), gridColor});

                verts.append({QVector3D(cellOrigin.x() - cellHalf, 0.0f, cellOrigin.z() + d), gridColor});
                verts.append({QVector3D(cellOrigin.x() + cellHalf, 0.0f, cellOrigin.z() + d), gridColor});

                verts.append({QVector3D(cellOrigin.x() - d, 0.0f, cellOrigin.z() - cellHalf), gridColor});
                verts.append({QVector3D(cellOrigin.x() - d, 0.0f, cellOrigin.z() + cellHalf), gridColor});

                verts.append({QVector3D(cellOrigin.x() + d, 0.0f, cellOrigin.z() - cellHalf), gridColor});
                verts.append({QVector3D(cellOrigin.x() + d, 0.0f, cellOrigin.z() + cellHalf), gridColor});
            }

            m_cellGridVBO.build(verts, GL_LINES);
        }

        glDisable(GL_DEPTH_TEST);

        glLineWidth(2.0f);
        m_cellGridVBO.draw(m_overlayShader, mvp);
        glLineWidth(1.0f);

        glEnable(GL_DEPTH_TEST);
    }

    // Render exterior terrain and water plane
    if (m_terrain.hasTerrain) {
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(2.0f, 2.0f);
        if (m_terrainMeshVBO.vertexCount > 0) {
            m_terrainMeshVBO.draw(m_terrainShader ? m_terrainShader : m_overlayShader, mvp,
                                  mLightDir, mLightColor, mAmbientStrength, m_terrainTexture);
        } else if (m_terrainSolidVBO.vertexCount > 0) {
            m_terrainSolidVBO.draw(m_overlayShader, mvp);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);

        if (wireframeMode && m_terrainWireVBO.vertexCount > 0) {
            glLineWidth(1.0f);
            m_terrainWireVBO.draw(m_overlayShader, mvp);
        }
    }
    if (m_terrain.hasWater && m_waterSolidVBO.vertexCount > 0) {
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        m_waterSolidVBO.draw(m_overlayShader, mvp);
    }
    if (!cellReferences.isEmpty()) {
        QVector<bool> refHasModel(cellReferences.size(), false);

        // 1. Render actual 3D textured models for references that have meshes
        shaderProgram->bind();
        shaderProgram->setUniformValue("mProjection", proj);
        shaderProgram->setUniformValue("mView", view);
        shaderProgram->setUniformValue("lightDir", mLightDir);
        shaderProgram->setUniformValue("lightColor", mLightColor);
        shaderProgram->setUniformValue("ambientStrength", mDefaultLighting ? 0.45f : mAmbientStrength);
        shaderProgram->setUniformValue("specularStrength", 1.0f);
        shaderProgram->setUniformValue("uSkinned", false);
        shaderProgram->setUniformValue("tex", 0);
        shaderProgram->setUniformValue("alphaTex", 1);
        shaderProgram->setUniformValue("useAlphaMask", false);
        ensureDefaultTexture();

        glEnable(GL_DEPTH_TEST);
        vao.bind();

        const int stride = 12 * sizeof(float);

        for (int i = 0; i < cellReferences.size(); ++i) {
            const ViewportCellRef& ref = cellReferences[i];
            if (!ref.enabled) continue;

            CellModel* model = getOrLoadCellModel(ref.modelPath);
            if (!model) continue;
            if (!model->gpuReady)
                uploadCellModelGpu(*model, model->nifDir);   // context is current here
            if (!model->gpuReady) continue;                  // failed upload: retry next paint

            refHasModel[i] = true;

            QMatrix4x4 modelMat;
            modelMat.translate(ref.position);
            modelMat *= refRotationMatrix(ref);
            modelMat.scale(ref.scale);

            shaderProgram->setUniformValue("mModel", modelMat);

            model->vbo.bind();
            model->ibo.bind();

            shaderProgram->enableAttributeArray(0);
            shaderProgram->setAttributeBuffer(0, GL_FLOAT, 0, 3, stride);
            shaderProgram->enableAttributeArray(1);
            shaderProgram->setAttributeBuffer(1, GL_FLOAT, 3 * sizeof(float), 3, stride);
            shaderProgram->enableAttributeArray(2);
            shaderProgram->setAttributeBuffer(2, GL_FLOAT, 6 * sizeof(float), 2, stride);
            shaderProgram->enableAttributeArray(3);
            shaderProgram->setAttributeBuffer(3, GL_FLOAT, 8 * sizeof(float), 4, stride);

            const bool selected = isRefSelected(i);
            const bool hovered = (i == mHoverRefIndex);

            for (const auto& sub : model->shapes) {
                QVector3D col = sub.baseColor;
                if (selected) {
                    col = QVector3D(0.2f, 0.85f, 1.0f);
                } else if (hovered) {
                    col = QVector3D(1.0f, 1.0f, 1.0f);
                }
                shaderProgram->setUniformValue("objectColor", col);
                shaderProgram->setUniformValue("specularColor", sub.specularColor);
                shaderProgram->setUniformValue("emissionColor", selected ? QVector3D(0.15f, 0.25f, 0.35f) : sub.emissionColor);
                shaderProgram->setUniformValue("shininess", sub.specularExponent);
                shaderProgram->setUniformValue("opacity", sub.opacity);

                if (sub.texture && sub.texture->isCreated()) {
                    sub.texture->bind(0);
                    shaderProgram->setUniformValue("useTexture", true);
                } else {
                    defaultTexture->bind(0);
                    shaderProgram->setUniformValue("useTexture", false);
                }

                // Alpha cutout is the only use of the mask, so sampling it only
                // when there is no albedo keeps textured decals on one stream.
                bool hasAlphaMask = false;
                if (sub.alphaTexture && sub.alphaTexture->isCreated() && !(sub.texture && sub.texture->isCreated())) {
                    sub.alphaTexture->bind(1);
                    hasAlphaMask = true;
                }
                shaderProgram->setUniformValue("useAlphaMask", hasAlphaMask);

                glDrawElements(GL_TRIANGLES, sub.indexCount, GL_UNSIGNED_INT,
                               reinterpret_cast<void*>(static_cast<quintptr>(sub.indexStart * sizeof(quint32))));
            }

            model->vbo.release();
            model->ibo.release();
        }

        shaderProgram->release();

        if (m_cellRefVBO.dirty || m_cellRefSolidVBO.dirty) {
            QVector<OverlayVertex> lineVerts;
            QVector<OverlayVertex> solidVerts;

            // 6 faces of an oriented box: 2 triangles per face (36 indices)
            static const int boxFaces[36] = {
                // Bottom (-Z)
                0, 2, 1,  0, 3, 2,
                // Top (+Z)
                4, 5, 6,  4, 6, 7,
                // Front (-Y)
                0, 1, 5,  0, 5, 4,
                // Back (+Y)
                2, 3, 7,  2, 7, 6,
                // Left (-X)
                0, 4, 7,  0, 7, 3,
                // Right (+X)
                1, 6, 5,  1, 2, 6
            };
            static const float faceShade[6] = {
                0.40f, 0.95f, 0.70f, 0.55f, 0.60f, 0.80f
            };
            static const int boxEdges[24] = {
                0,1, 1,2, 2,3, 3,0,
                4,5, 5,6, 6,7, 7,4,
                0,4, 1,5, 2,6, 3,7
            };

            // Starfield exterior cells are 100m across vs 4096 Skyrim/FO4 units;
            // keep fallback marker sizes proportional so unmodeled light/FX refs
            // never swallow city blocks as 56-meter opaque beige cubes.
            const float refUnitScale =
                (m_terrain.cellUnits > 0.0f && m_terrain.cellUnits <= 200.0f) ? (1.0f / 64.0f) : 1.0f;

            for (int i = 0; i < cellReferences.size(); ++i) {
                const ViewportCellRef& ref = cellReferences[i];
                const bool selected = isRefSelected(i);
                const bool hovered = (i == mHoverRefIndex);
                const bool hasModel = refHasModel.value(i, false);
                const QVector3D pos = ref.position;
                const QMatrix4x4 rot = refRotationMatrix(ref);
                const float half = (selected ? 36.0f : 28.0f) * refUnitScale * qMax(0.1f, ref.scale);

                QVector3D baseCol(0.78f, 0.74f, 0.68f);
                QVector3D edgeCol(0.20f, 0.20f, 0.24f);
                float armLen = 32.0f * refUnitScale;
                if (selected) {
                    baseCol = QVector3D(0.0f, 0.90f, 1.0f);
                    edgeCol = QVector3D(1.0f, 0.85f, 0.0f);
                    armLen = 52.0f * refUnitScale;
                } else if (hovered) {
                    baseCol = QVector3D(0.95f, 0.95f, 1.0f);
                    edgeCol = QVector3D(1.0f, 1.0f, 1.0f);
                    armLen = 40.0f * refUnitScale;
                }

                // 3D oriented bounding box corners in local space
                const QVector3D localCorners[8] = {
                    QVector3D(-half, -half, -half),
                    QVector3D( half, -half, -half),
                    QVector3D( half,  half, -half),
                    QVector3D(-half,  half, -half),
                    QVector3D(-half, -half,  half),
                    QVector3D( half, -half,  half),
                    QVector3D( half,  half,  half),
                    QVector3D(-half,  half,  half)
                };
                QVector3D worldCorners[8];
                for (int c = 0; c < 8; ++c) {
                    worldCorners[c] = pos + rot.map(localCorners[c]);
                }

                // Solid shaded faces only when selected/hovered or truly lacking a model path
                if (!hasModel && (selected || hovered || ref.modelPath.isEmpty())) {
                    for (int f = 0; f < 6; ++f) {
                        const QVector3D faceCol = baseCol * faceShade[f];
                        for (int v = 0; v < 6; ++v) {
                            solidVerts.append({ worldCorners[boxFaces[f * 6 + v]], faceCol });
                        }
                    }
                }

                // Wireframe edges: for unmodeled refs, or when selected / hovered
                if (!hasModel || selected || hovered) {
                    for (int e = 0; e < 12; ++e) {
                        lineVerts.append({ worldCorners[boxEdges[e * 2]], edgeCol });
                        lineVerts.append({ worldCorners[boxEdges[e * 2 + 1]], edgeCol });
                    }
                }

                // Center cross marker: for unmodeled refs
                if (!hasModel && ref.enabled) {
                    const QVector3D h1 = pos - rot.map(QVector3D(armLen, 0, 0));
                    const QVector3D h2 = pos + rot.map(QVector3D(armLen, 0, 0));
                    const QVector3D v1 = pos - rot.map(QVector3D(0, 0, armLen));
                    const QVector3D v2 = pos + rot.map(QVector3D(0, 0, armLen));
                    lineVerts.append({h1, edgeCol});
                    lineVerts.append({h2, edgeCol});
                    lineVerts.append({v1, edgeCol});
                    lineVerts.append({v2, edgeCol});
                }

                // Selected / hovered orientation axes
                if (selected || hovered) {
                    const float axisLen = half * 1.6f;
                    lineVerts.append({ pos, QVector3D(1.0f, 0.2f, 0.2f) });
                    lineVerts.append({ pos + rot.map(QVector3D(axisLen, 0, 0)), QVector3D(1.0f, 0.2f, 0.2f) });
                    lineVerts.append({ pos, QVector3D(0.2f, 1.0f, 0.2f) });
                    lineVerts.append({ pos + rot.map(QVector3D(0, axisLen, 0)), QVector3D(0.2f, 1.0f, 0.2f) });
                    lineVerts.append({ pos, QVector3D(0.2f, 0.2f, 1.0f) });
                    lineVerts.append({ pos + rot.map(QVector3D(0, 0, axisLen)), QVector3D(0.2f, 0.2f, 1.0f) });
                }
            }

            m_cellRefSolidVBO.build(solidVerts, GL_TRIANGLES);
            m_cellRefVBO.build(lineVerts, GL_LINES);
        }

        // Draw solid 3D reference shapes with depth test and polygon offset to eliminate Z-fighting
        if (m_cellRefSolidVBO.vertexCount > 0) {
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1.0f, 1.0f);
            m_cellRefSolidVBO.draw(m_overlayShader, mvp);
            glDisable(GL_POLYGON_OFFSET_FILL);
        }

        // Draw wireframe outlines cleanly in front
        if (m_cellRefVBO.vertexCount > 0) {
            glLineWidth(1.5f);
            m_cellRefVBO.draw(m_overlayShader, mvp);
            glLineWidth(1.0f);
        }
    }
    // Marquee selection rectangle: screen-space quad mapped back to model
    // space so the existing overlay shader can draw it. Rebuilt every paint
    // while the drag is live, because the corners move every mouse event.
    if (mMarqueeSelecting)
    {
        const QSize size = glWidget ? glWidget->size() : QSize(1, 1);
        const int w = qMax(1, size.width());
        const int h = qMax(1, size.height());
        const QRect bounds = QRect(mMarqueeStart, mMarqueeCurrent).normalized();
        auto toModel = [&](const QPointF& p) {
            return QVector3D(2.0f * static_cast<float>(p.x()) / w - 1.0f,
                             1.0f - 2.0f * static_cast<float>(p.y()) / h,
                             0.0f);
        };
        const QVector3D white(1.0f, 1.0f, 1.0f);
        const QVector3D corners[4] = {
            toModel(bounds.topLeft()), toModel(bounds.topRight()),
            toModel(bounds.bottomRight()), toModel(bounds.bottomLeft())
        };
        QVector<OverlayVertex> marqueeVerts;
        for (int i = 0; i < 4; ++i)
        {
            marqueeVerts.append({ corners[i], white });
            marqueeVerts.append({ corners[(i + 1) % 4], white });
        }
        m_marqueeVBO.build(marqueeVerts, GL_LINES);
        m_marqueeVBO.dirty = false;
    }
    if (m_marqueeVBO.vertexCount > 0) {
        glDisable(GL_DEPTH_TEST);
        glLineWidth(1.0f);
        m_marqueeVBO.draw(m_overlayShader, QMatrix4x4());
        glEnable(GL_DEPTH_TEST);
    }

    // Standalone preview primitive (cube/cylinder/plane/sphere)
    if (m_primitiveVBO.vertexCount > 0) {
        m_primitiveVBO.draw(m_overlayShader, mvp);
    }

    // Transform gizmo for the selected reference
    if (!m_firstPersonMode && mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size()
        && mEditMode != EditMode::Select)
    {
        const ViewportCellRef& ref = cellReferences[mSelectedRefIndex];
        const gizmo::ViewTransform t{ view, model, proj, glWidget->size() };
        const float len = gizmo::worldSizeForPixels(t, 90.0f);
        glDisable(GL_DEPTH_TEST);
        glLineWidth(2.5f);
        if (mEditMode == EditMode::Move)      { buildTranslateGizmo(len, ref.position, mHoverAxis); m_translateGizmoVBO.draw(m_overlayShader, mvp); }
        else if (mEditMode == EditMode::Rotate){ buildRotateGizmo(len, ref.position, mHoverAxis);   m_rotateGizmoVBO.draw(m_overlayShader, mvp); }
        else if (mEditMode == EditMode::Scale){ buildScaleGizmo(len, ref.position, mHoverAxis);     m_scaleGizmoVBO.draw(m_overlayShader, mvp); }
        glLineWidth(1.0f);
        glEnable(GL_DEPTH_TEST);
    }

    if (m_tracerVBO.vertexCount > 0) {
        glEnable(GL_DEPTH_TEST);
        glLineWidth(2.5f);
        m_tracerVBO.draw(m_overlayShader, mvp);
        glLineWidth(1.0f);
    }

    if (m_particleSystem && m_particleRenderer) {
        m_particleRenderer->render(m_particleSystem, modelView, proj);
    }

    vao.release();

    if (axisEnabled) {
        QRect vp(QPoint(0, 0), glWidget->size());
        int h = glWidget->height();

        QVector3D xScreen = QVector3D(5, 0, 0).project(modelView, proj, vp);
        QVector3D yScreen = QVector3D(0, 5, 0).project(modelView, proj, vp);
        QVector3D zScreen = QVector3D(0, 0, 5).project(modelView, proj, vp);

        QPainter painter(glWidget);
        painter.setFont(QFont("Arial", 10));

        auto label = [&](const QVector3D& s, const QString& text, const QColor& color) {
            if (s.z() >= 0.0f && s.z() <= 1.0f) {
                painter.setPen(color);
                painter.drawText(QPointF(s.x() + 4, h - s.y() - 4), text);
            }
        };

        label(xScreen, "X", QColor(255, 50, 50));
        label(yScreen, "Y", QColor(50, 255, 50));
        label(zScreen, "Z", QColor(50, 50, 255));
    }
    if (m_emptyHintLabel) {
        const bool showHint = !m_firstPersonMode
            && (!nifParser && cellReferences.isEmpty() && !m_terrain.hasTerrain && !isShowingPreviewPrimitive());
        const QRect gRect(glWidget->mapTo(this, QPoint(0, 0)), glWidget->size());
        if (m_emptyHintLabel->geometry() != gRect)
            m_emptyHintLabel->setGeometry(gRect);
        if (m_emptyHintLabel->isVisible() != showHint)
            m_emptyHintLabel->setVisible(showHint);
        if (showHint)
            m_emptyHintLabel->raise();
    }
    updateHintOverlay();
    // Overlay text was drawn above, so keep the context current until it is done.
    glWidget->doneCurrent();

}

void NifViewportWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    glWidget->resize(event->size());
    updateCamera();
    updateHintOverlay();
}

void NifViewportWidget::setEditMode(EditMode mode)
{
    mEditMode = mode;
    if (mActionSelect) mActionSelect->setChecked(mode == EditMode::Select);
    if (mActionMove) mActionMove->setChecked(mode == EditMode::Move);
    if (mActionRotate) mActionRotate->setChecked(mode == EditMode::Rotate);
    if (mActionScale) mActionScale->setChecked(mode == EditMode::Scale);
    mHoverAxis = -1;
    glWidget->update();
}

gizmo::ViewTransform NifViewportWidget::currentViewTransform() const
{
    const float w = glWidget ? static_cast<float>(glWidget->width()) : 800.0f;
    const float h = glWidget ? qMax(1.0f, static_cast<float>(glWidget->height())) : 600.0f;
    const float aspect = w / h;

    const bool isCellMode = (!cellReferences.isEmpty() || m_terrain.hasTerrain);

    QMatrix4x4 model;
    QMatrix4x4 view;
    QMatrix4x4 proj;

    if (m_firstPersonMode)
    {
        const float yawRad = m_fpsYawDeg * 3.14159265f / 180.0f;
        const float pitchRad = qBound(-89.0f, m_fpsPitchDeg, 89.0f) * 3.14159265f / 180.0f;
        const float cp = std::cos(pitchRad);
        const QVector3D forward(
            std::sin(yawRad) * cp,
            std::cos(yawRad) * cp,
            std::sin(pitchRad));
        const QVector3D worldUp(0.0f, 0.0f, 1.0f);
        view.lookAt(m_fpsEyePos, m_fpsEyePos + forward, worldUp);
        proj.perspective(70.0f, aspect, 4.0f, 250000.0f);
        return { view, model, proj, glWidget ? glWidget->size() : QSize(800, 600) };
    }

    if (isCellMode)
    {
        float radius = 0.f;
        QVector3D center(0.f, 0.f, 0.f);
        int counted = 0;
        for (const ViewportCellRef& ref : cellReferences) {
            const QPair<QVector3D, QVector3D> obb = refObb(ref);
            if (std::isfinite(obb.first.x()) && std::isfinite(obb.first.y()) && std::isfinite(obb.first.z())) {
                center += obb.first;
                ++counted;
            }
        }
        if (counted > 0) {
            center /= float(counted);
            for (const ViewportCellRef& ref : cellReferences) {
                const QPair<QVector3D, QVector3D> obb = refObb(ref);
                if (std::isfinite(obb.first.x()) && std::isfinite(obb.first.y()) && std::isfinite(obb.first.z())
                    && std::isfinite(obb.second.x()))
                {
                    const float reach = (obb.first - center).length() + obb.second.length();
                    if (std::isfinite(reach))
                        radius = qMax(radius, reach);
                }
            }
            const float cUnits = (m_terrain.cellUnits > 0.0f) ? m_terrain.cellUnits : 4096.0f;
            radius = qMax(radius, 1.0f);
            if (m_terrain.hasTerrain)
                radius = qMax(radius, cUnits * 0.5f);
            // Cell contents span wildly different unit scales across families
            // (Starfield NIFs are ~2 units vs Oblivion props in the hundreds),
            // so orbit from the staged references' own bounds, not a fixed 1200.
            const float offCam = QVector3D(center - cameraPos).length();
            const float dist = qMax(2.0f, radius * 2.2f + offCam) / qMax(0.05f, zoom);
            proj.perspective(60.0f, aspect, qMax(0.05f, dist / 2000.f), dist * 10.f + 100.f);
            view.translate(0.f, 0.f, -dist);
            view.rotate(rotationX, 1.f, 0.f, 0.f);
            view.rotate(rotationY, 0.f, 0.f, 1.f);
            view.translate(-center);
        } else if (m_terrain.hasTerrain) {
            const float cUnits = (m_terrain.cellUnits > 0.0f) ? m_terrain.cellUnits : 4096.0f;
            center = QVector3D(m_terrain.centerCellX * cUnits + cUnits * 0.5f,
                               m_terrain.centerCellY * cUnits + cUnits * 0.5f,
                               m_terrain.baseHeight);
            radius = cUnits * 0.707f;
            const float offCam = QVector3D(center - cameraPos).length();
            const float dist = qMax(2.0f, radius * 2.2f + offCam) / qMax(0.05f, zoom);
            proj.perspective(60.0f, aspect, qMax(0.05f, dist / 2000.f), dist * 10.f + 100.f);
            view.translate(0.f, 0.f, -dist);
            view.rotate(rotationX, 1.f, 0.f, 0.f);
            view.rotate(rotationY, 0.f, 0.f, 1.f);
            view.translate(-center);
        } else {
            proj.perspective(60.0f, aspect, 10.f, 250000.f);
            const float dist = 1200.f / qMax(0.05f, zoom);
            view.translate(0.f, 0.f, -dist);
            view.rotate(rotationX, 1.f, 0.f, 0.f);
            view.rotate(rotationY, 0.f, 0.f, 1.f);
            view.translate(-cameraPos);
        }
    }
    else
    {
        // Frame the mesh itself: put its bounding sphere in view and size the
        // ortho window to it. Starfield weapons/props are in meters (~0.2-0.9m),
        // so keep the radius floor small (0.05) instead of clamping to 1.0.
        const float radius = qMax(0.05f, m_modelRadius * 1.15f);
        const float halfExtent = radius / qMax(0.01f, zoom);
        model.translate(-m_modelCentre);
        // Bethesda NIFs are Z-up; QMatrix4x4::rotate takes degrees (not radians).
        view.rotate(rotationX, 1.0f, 0.0f, 0.0f);
        view.rotate(rotationY, 0.0f, 0.0f, 1.0f);
        view.translate(-cameraPos);
        const float clipZ = qMax(50.0f, radius * 20.0f);
        proj.ortho(-halfExtent * aspect, halfExtent * aspect, -halfExtent, halfExtent,
                   -clipZ, clipZ);
    }

    return { view, model, proj, glWidget ? glWidget->size() : QSize(800, 600) };
}

void NifViewportWidget::buildTranslateGizmo(float len, const QVector3D& origin, int highlightAxis)
{
    static const QVector3D axisDirs[3] = {
        QVector3D(1.0f, 0.0f, 0.0f), QVector3D(0.0f, 1.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f)
    };
    static const QVector3D perpU[3] = {
        QVector3D(0.0f, 1.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f)
    };
    static const QVector3D perpV[3] = {
        QVector3D(0.0f, 0.0f, 1.0f), QVector3D(0.0f, 0.0f, 1.0f), QVector3D(0.0f, 1.0f, 0.0f)
    };
    static const QVector3D axisColors[3] = {
        QVector3D(0.9f, 0.2f, 0.2f), QVector3D(0.2f, 0.9f, 0.2f), QVector3D(0.3f, 0.3f, 0.9f)
    };

    QVector<OverlayVertex> verts;
    verts.reserve(13 * 3);
    const float halfWidth = len * 0.014f;
    for (int i = 0; i < 3; ++i) {
        const bool hl = (i == highlightAxis);
        const float effLen = hl ? len * 1.15f : len;
        const QVector3D color = hl ? QVector3D(1.0f, 1.0f, 1.0f) : axisColors[i];
        const QVector3D tip = origin + axisDirs[i] * effLen;
        const QVector3D side = perpU[i] * halfWidth;
        verts.append({origin - side, color});
        verts.append({origin + side, color});
        verts.append({tip + side, color});
        verts.append({origin - side, color});
        verts.append({tip + side, color});
        verts.append({tip - side, color});
        const float baseR = len * 0.12f;
        const QVector3D baseCenter = tip - axisDirs[i] * baseR;
        QVector3D ring[3];
        for (int k = 0; k < 3; ++k) {
            const float a = k * 2.0f * 3.14159265f / 3.0f;
            ring[k] = baseCenter + (perpU[i] * std::cos(a) + perpV[i] * std::sin(a)) * baseR;
        }
        verts.append({tip, color});
        verts.append({ring[0], color});
        verts.append({ring[1], color});
        verts.append({tip, color});
        verts.append({ring[1], color});
        verts.append({ring[2], color});
        verts.append({tip, color});
        verts.append({ring[2], color});
        verts.append({ring[0], color});
    }
    m_translateGizmoVBO.build(verts, GL_TRIANGLES);
}

void NifViewportWidget::buildRotateGizmo(float len, const QVector3D& origin, int highlightAxis)
{
    static const QVector3D perpU[3] = {
        QVector3D(0.0f, 1.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f)
    };
    static const QVector3D perpV[3] = {
        QVector3D(0.0f, 0.0f, 1.0f), QVector3D(0.0f, 0.0f, 1.0f), QVector3D(0.0f, 1.0f, 0.0f)
    };
    static const QVector3D axisColors[3] = {
        QVector3D(0.9f, 0.2f, 0.2f), QVector3D(0.2f, 0.9f, 0.2f), QVector3D(0.3f, 0.3f, 0.9f)
    };

    const int segments = 48;
    QVector<OverlayVertex> verts;
    verts.reserve(3 * segments * 2);
    for (int i = 0; i < 3; ++i) {
        const QVector3D color = (i == highlightAxis) ? QVector3D(1.0f, 1.0f, 1.0f) : axisColors[i];
        for (int s = 0; s < segments; ++s) {
            const float a0 = static_cast<float>(s) / segments * 2.0f * 3.14159265f;
            const float a1 = static_cast<float>(s + 1) / segments * 2.0f * 3.14159265f;
            const QVector3D p0 = origin + (perpU[i] * std::cos(a0) + perpV[i] * std::sin(a0)) * len;
            const QVector3D p1 = origin + (perpU[i] * std::cos(a1) + perpV[i] * std::sin(a1)) * len;
            verts.append({p0, color});
            verts.append({p1, color});
        }
    }
    m_rotateGizmoVBO.build(verts, GL_LINES);
}

void NifViewportWidget::buildScaleGizmo(float len, const QVector3D& origin, int highlightAxis)
{
    static const QVector3D axisDirs[3] = {
        QVector3D(1.0f, 0.0f, 0.0f), QVector3D(0.0f, 1.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f)
    };
    static const QVector3D perpU[3] = {
        QVector3D(0.0f, 1.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f), QVector3D(1.0f, 0.0f, 0.0f)
    };
    static const QVector3D axisColors[3] = {
        QVector3D(0.9f, 0.2f, 0.2f), QVector3D(0.2f, 0.9f, 0.2f), QVector3D(0.3f, 0.3f, 0.9f)
    };
    static const int cubeFaces[36] = {
        0,1,2, 0,2,3,
        5,4,7, 5,7,6,
        4,0,3, 4,3,7,
        1,5,6, 1,6,2,
        3,2,6, 3,6,7,
        4,5,1, 4,1,0
    };

    QVector<OverlayVertex> verts;
    verts.reserve(12 * 3);
    const float halfWidth = len * 0.014f;
    for (int i = 0; i < 3; ++i) {
        const bool hl = (i == highlightAxis);
        const QVector3D color = hl ? QVector3D(1.0f, 1.0f, 1.0f) : axisColors[i];
        const QVector3D tip = origin + axisDirs[i] * len;
        const QVector3D side = perpU[i] * halfWidth;
        verts.append({origin - side, color});
        verts.append({origin + side, color});
        verts.append({tip + side, color});
        verts.append({origin - side, color});
        verts.append({tip + side, color});
        verts.append({tip - side, color});
        const float h = len * 0.10f;
        const QVector3D corners[8] = {
            tip + QVector3D(-h, -h, -h),
            tip + QVector3D( h, -h, -h),
            tip + QVector3D( h,  h, -h),
            tip + QVector3D(-h,  h, -h),
            tip + QVector3D(-h, -h,  h),
            tip + QVector3D( h, -h,  h),
            tip + QVector3D( h,  h,  h),
            tip + QVector3D(-h,  h,  h)
        };
        for (int f = 0; f < 36; ++f) {
            verts.append({corners[cubeFaces[f]], color});
        }
    }
    m_scaleGizmoVBO.build(verts, GL_TRIANGLES);
}

int NifViewportWidget::pickGizmoAxis(const QPoint& pos, const gizmo::ViewTransform& t)
{
    if (mSelectedRefIndex < 0 || mSelectedRefIndex >= cellReferences.size()) return -1;
    const QVector3D origin = cellReferences[mSelectedRefIndex].position;
    const float len = gizmo::worldSizeForPixels(t, 90.0f);
    const QVector3D axisDirs[3] = {
        QVector3D(1.0f, 0.0f, 0.0f), QVector3D(0.0f, 1.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f)
    };
    for (int i = 0; i < 3; ++i) {
        const float d = gizmo::axisPickDistance(t, QPointF(pos), origin, axisDirs[i], len);
        if (d >= 0.0f && d <= 14.0f) return i;
    }
    return -1;
}

QMatrix4x4 NifViewportWidget::refRotationMatrix(const ViewportCellRef& ref)
{
    QMatrix4x4 rotation;
    const float toDeg = 57.2957795f;
    rotation.rotate(ref.rotZ * toDeg, 0.0f, 0.0f, 1.0f);
    rotation.rotate(ref.rotY * toDeg, 0.0f, 1.0f, 0.0f);
    rotation.rotate(ref.rotX * toDeg, 1.0f, 0.0f, 0.0f);
    return rotation;
}

QPair<QVector3D, QVector3D> NifViewportWidget::refObb(const ViewportCellRef& ref) const
{
    float scale = (ref.scale > 0.001f && std::isfinite(ref.scale)) ? ref.scale : 1.0f;
    if (!ref.modelPath.isEmpty()) {
        QString norm = ref.modelPath;
        norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
        while (norm.startsWith(QLatin1Char('/')))
            norm.remove(0, 1);
        auto it = m_cellModelCache.find(norm);
        if (it != m_cellModelCache.end() && it.value()->loaded) {
            CellModel* m = it.value();
            QVector3D worldCenter = ref.position + refRotationMatrix(ref).map(m->centerOffset * scale);
            QVector3D extents = m->extents * scale;
            if (std::isfinite(worldCenter.x()) && std::isfinite(worldCenter.y()) && std::isfinite(worldCenter.z())
                && std::isfinite(extents.x()) && std::isfinite(extents.y()) && std::isfinite(extents.z()))
            {
                return { worldCenter, extents };
            }
        }
    }
    const float half = 32.0f * scale;
    return { ref.position, QVector3D(half, half, half) };
}
int NifViewportWidget::pickRefMarker(const QPoint& pos, const gizmo::ViewTransform& t)
{
    const gizmo::PickRay ray = gizmo::pickRay(t, QPointF(pos));
    int best = -1;
    float bestDist = -1.0f;
    for (int i = 0; i < cellReferences.size(); ++i)
    {
        const QPair<QVector3D, QVector3D> obb = refObb(cellReferences[i]);
        const float dist = gizmo::rayObbDistance(
            ray.origin, ray.direction, obb.first, obb.second,
            refRotationMatrix(cellReferences[i]));
        if (dist < 0.0f)
            continue;
        if (best < 0 || dist < bestDist)
        {
            best = i;
            bestDist = dist;
        }
    }
    if (best >= 0)
        return best;

    // Screen-space marker fallback: the 11px radius used before OBBs.
    int fallback = -1;
    float fallbackDist = 11.0f;
    const QPointF p(pos);
    for (int i = 0; i < cellReferences.size(); ++i) {
        const QVector3D s = gizmo::worldToScreen(t, cellReferences[i].position);
        const float dx = s.x() - p.x();
        const float dy = s.y() - p.y();
        const float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < fallbackDist) {
            fallbackDist = dist;
            fallback = i;
        }
    }
    return fallback;
}

void NifViewportWidget::applyGizmoDrag(const QPoint& currentPos)
{
    if (mSelectedRefIndex < 0 || mSelectedRefIndex >= cellReferences.size()) return;
    ViewportCellRef& ref = cellReferences[mSelectedRefIndex];
    const gizmo::ViewTransform t = currentViewTransform();
    const QVector3D axisDir = mGizmoAxis == 0 ? QVector3D(1,0,0) : mGizmoAxis == 1 ? QVector3D(0,1,0) : QVector3D(0,0,1);
    const QPointF delta = QPointF(currentPos) - QPointF(mGizmoStartScreen);
    switch (mEditMode)
    {
    case EditMode::Move:
    {
        const float d = gizmo::dragDeltaAlongAxis(t, mGizmoStartPos, axisDir, delta);
        float v = mGizmoStartPos[mGizmoAxis] + d;
        if (mSnapToGrid) v = gizmo::snapToStep(v, mSnapGridSize);
        QVector3D newPos = mGizmoStartPos;
        newPos[mGizmoAxis] = v;
        ref.position = newPos;
        break;
    }
    case EditMode::Rotate:
    {
        const float angle = gizmo::arcballRotation(t, mGizmoStartPos, QPointF(mGizmoStartScreen), QPointF(currentPos));
        float snapped = mSnapToAngle ? gizmo::snapDegrees(angle, mSnapAngleIncrement) : angle;
        ref.rotX = mGizmoStartRotRad[0];
        ref.rotY = mGizmoStartRotRad[1];
        ref.rotZ = mGizmoStartRotRad[2];
        float& target = mGizmoAxis == 0 ? ref.rotX : mGizmoAxis == 1 ? ref.rotY : ref.rotZ;
        target = mGizmoStartRotRad[mGizmoAxis] + snapped * 3.14159265f / 180.0f;
        break;
    }
    case EditMode::Scale:
    {
        const float d = gizmo::dragDeltaAlongAxis(t, mGizmoStartPos, axisDir, delta);
        const float worldLen = gizmo::worldSizeForPixels(t, 90.0f);
        float s = mGizmoStartScale * (1.0f + d / worldLen);
        ref.scale = qBound(0.01f, s, 100.0f);
        break;
    }
    case EditMode::Select: break;
    }
    emit refTransformPreview(cellReferences[mSelectedRefIndex].dataIndex,
                             ref.position, QVector3D(ref.rotX, ref.rotY, ref.rotZ), ref.scale);
    m_cellRefVBO.dirty = true;
    m_cellRefSolidVBO.dirty = true;
    updateCoordinateReadout();
    glWidget->update();
}

void NifViewportWidget::commitGizmoDrag()
{
    mGizmoDragging = false;
    if (mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size()) {
        const ViewportCellRef& ref = cellReferences[mSelectedRefIndex];
        emit refTransformCommitted(ref.dataIndex, ref.position,
                                   QVector3D(ref.rotX, ref.rotY, ref.rotZ), ref.scale);
    }
    mGizmoAxis = -1;
    mHoverAxis = -1;
    glWidget->update();
}

void NifViewportWidget::mousePressEvent(QMouseEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        event->accept();
        return;
    }
    if (m_firstPersonMode) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (event->button() == Qt::LeftButton) {
        const gizmo::ViewTransform t = currentViewTransform();
        if (mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size()
            && mEditMode != EditMode::Select)
        {
            const int axis = pickGizmoAxis(event->pos(), t);
            if (axis >= 0) {
                mGizmoDragging = true;
                mGizmoAxis = axis;
                mHoverAxis = axis;
                mGizmoStartScreen = event->pos();
                const ViewportCellRef& ref = cellReferences[mSelectedRefIndex];
                mGizmoStartPos = ref.position;
                mGizmoStartRotRad[0] = ref.rotX; mGizmoStartRotRad[1] = ref.rotY; mGizmoStartRotRad[2] = ref.rotZ;
                mGizmoStartScale = ref.scale;
                setCursor(Qt::SizeAllCursor);
                return; // don't orbit
            }
        }
        const int refIdx = pickRefMarker(event->pos(), t);
        if (refIdx >= 0) {
            if (event->modifiers() & Qt::ShiftModifier)
            {
                // Shift+Click toggles set membership; the last member stays the
                // gizmo anchor.
                QVector<int> members = mSelectedRefIndices;
                if (members.contains(refIdx))
                    members.removeAll(refIdx);
                else
                    members.append(refIdx);
                setSelectedRefIndices(members);
            }
            else
            {
                setSelectedRefIndex(refIdx);
                emit refSelected(cellReferences[refIdx].dataIndex);
            }
            return; // don't orbit
        }
        // Drag on empty space starts a selection rectangle. A plain click falls
        // through to orbiting, so click behavior is unchanged.
        mMarqueeSelecting = true;
        mMarqueeStart = event->pos();
        mMarqueeCurrent = event->pos();
        return;
    } else if (event->button() == Qt::RightButton || event->button() == Qt::MiddleButton) {
        dragging = true;
        lastMousePos = event->pos();
        return;
    }
}
void NifViewportWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        event->accept();
        return;
    }
    if (m_firstPersonMode) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    if (mGizmoDragging && mGizmoAxis >= 0) {
        applyGizmoDrag(event->pos());
        return;
    }

    if (mMarqueeSelecting) {
        mMarqueeCurrent = event->pos();
        m_marqueeVBO.dirty = true;
        if (glWidget) glWidget->update();
        return;
    }

    if (dragging) {
        QPoint delta = event->pos() - lastMousePos;
        rotationX += delta.y() * 0.5f;
        rotationY += delta.x() * 0.5f;
        lastMousePos = event->pos();
        updateCamera();
        return;
    }

    const gizmo::ViewTransform t = currentViewTransform();
    if (mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size()
        && mEditMode != EditMode::Select)
    {
        const int axis = pickGizmoAxis(event->pos(), t);
        if (axis != mHoverAxis) {
            mHoverAxis = axis;
            if (glWidget) glWidget->update();
        }
        if (axis >= 0) {
            setCursor(Qt::SizeAllCursor);
        } else {
            unsetCursor();
        }
    } else {
        const int refIdx = pickRefMarker(event->pos(), t);
        if (refIdx != mHoverRefIndex) {
            mHoverRefIndex = refIdx;
            m_cellRefVBO.dirty = true;
            m_cellRefSolidVBO.dirty = true;
            if (glWidget) glWidget->update();
        }
        if (refIdx >= 0) {
            emit refHovered(cellReferences[refIdx].dataIndex);
        }
    }
}

void NifViewportWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        event->accept();
        return;
    }
    if (m_firstPersonMode) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    if (event->button() == Qt::LeftButton) {
        if (mGizmoDragging) {
            commitGizmoDrag();
        }
        if (mMarqueeSelecting) {
            mMarqueeSelecting = false;
            m_marqueeVBO.dirty = true;
            const int dx = qAbs(mMarqueeCurrent.x() - mMarqueeStart.x());
            const int dy = qAbs(mMarqueeCurrent.y() - mMarqueeStart.y());
            if (dx > 2 || dy > 2)
                selectMarqueeRect(QRect(mMarqueeStart, mMarqueeCurrent));
            if (glWidget) glWidget->update();
        }
    }
    if (event->button() == Qt::RightButton) {
        const int dx = qAbs(event->pos().x() - lastMousePos.x());
        const int dy = qAbs(event->pos().y() - lastMousePos.y());
        if (dx < 6 && dy < 6) {
            const gizmo::ViewTransform t = currentViewTransform();
            const int refIdx = pickRefMarker(event->pos(), t);
            if (refIdx >= 0 && refIdx < cellReferences.size()) {
                setSelectedRefIndex(refIdx);
                emit refSelected(cellReferences[refIdx].dataIndex);

                QMenu menu(this);
                QAction* actEdit = menu.addAction(tr("Edit Properties..."));
                menu.addSeparator();
                QAction* actDup = menu.addAction(tr("Duplicate\tCtrl+D"));
                QAction* actDel = menu.addAction(tr("Delete\tDel"));
                QAction* actDrop = menu.addAction(tr("Drop to Ground\tF"));

                QAction* chosen = menu.exec(event->globalPosition().toPoint());
                if (chosen == actEdit) {
                    emit refDoubleClicked(cellReferences[refIdx].baseFormId, cellReferences[refIdx].dataIndex);
                } else if (chosen == actDup) {
                    emit duplicateSelectionRequested();
                } else if (chosen == actDel) {
                    emit deleteSelectionRequested();
                } else if (chosen == actDrop) {
                    emit dropSelectionToGroundRequested();
                }
                dragging = false;
                unsetCursor();
                return;
            }

            // Empty viewport or Object Preview right-click menu
            QMenu menu(this);
            QAction* actReset = menu.addAction(tr("Reset Camera\tHome"));
            QAction* actFit = menu.addAction(tr("Fit to Window"));
            menu.addSeparator();
            QAction* actGrid = menu.addAction(tr("Show Grid"));
            actGrid->setCheckable(true);
            actGrid->setChecked(gridEnabled);
            QAction* actWire = menu.addAction(tr("Wireframe Mode"));
            actWire->setCheckable(true);
            actWire->setChecked(wireframeMode);
            QAction* actLight = menu.addAction(tr("Default Lighting"));
            actLight->setCheckable(true);
            actLight->setChecked(mDefaultLighting);
            QAction* actBlender = nullptr;
            QAction* actBlenderLive = nullptr;
            QAction* actHistory = nullptr;
            if (!currentNifFile.isEmpty()) {
                menu.addSeparator();
                actBlender = menu.addAction(tr("Open in Blender..."));
                actBlenderLive = menu.addAction(tr("Open in Blender (Live Sync)..."));
                actHistory = menu.addAction(tr("Version History / Revert..."));
            }

            QAction* chosen = menu.exec(event->globalPosition().toPoint());
            if (chosen == actReset) {
                resetViewToObject();
            } else if (chosen == actFit) {
                zoomToFit();
            } else if (chosen == actGrid) {
                setGridEnabled(actGrid->isChecked());
                emit displayFlagsChanged();
            } else if (chosen == actWire) {
                setWireframeMode(actWire->isChecked());
                emit displayFlagsChanged();
            } else if (chosen == actLight) {
                setDefaultLightingEnabled(actLight->isChecked());
            } else if (actBlender && chosen == actBlender) {
                emit openInBlenderRequested();
            } else if (actBlenderLive && chosen == actBlenderLive) {
                emit openInBlenderLiveSyncRequested();
            } else if (actHistory && chosen == actHistory) {
                AssetHistoryDialog dlg(currentNifFile, QFileInfo(currentNifFile).fileName(), this);
                connect(&dlg, &AssetHistoryDialog::assetReverted, this, [this](const QString& revertedPath) {
                    if (loadNif(revertedPath))
                        zoomToFit();
                });
                dlg.exec();
            }
            dragging = false;
            unsetCursor();
            return;
        }
    }
    dragging = false;
    unsetCursor();
    QWidget::mouseReleaseEvent(event);
}
void NifViewportWidget::wheelEvent(QWheelEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        event->accept();
        return;
    }
    if (m_firstPersonMode) {
        QWidget::wheelEvent(event);
        return;
    }
    zoom *= (event->angleDelta().y() > 0) ? 1.1f : 0.9f;
    zoom = qBound(0.1f, zoom, 10.0f);
    updateCamera();
}

void NifViewportWidget::keyPressEvent(QKeyEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        event->accept();
        return;
    }
    if (m_firstPersonMode) {
        QWidget::keyPressEvent(event);
        return;
    }
    const bool isCellMode = (!cellReferences.isEmpty() || m_terrain.hasTerrain);
    float moveSpeed = (isCellMode ? 64.0f : 0.5f / zoom) * m_cameraSpeedMultiplier;
    float rotXRad = rotationX * 3.14159265f / 180.0f;
    float rotYRad = rotationY * 3.14159265f / 180.0f;

    QVector3D forward(-sinf(rotYRad) * cosf(rotXRad),
                      cosf(rotYRad) * cosf(rotXRad),
                      sinf(rotXRad));
    QVector3D right(cosf(rotYRad), sinf(rotYRad), 0.0f);
    const bool flyingRightDrag = (QGuiApplication::mouseButtons() & Qt::RightButton);
    switch (event->key()) {
    case Qt::Key_Q:
        if (!flyingRightDrag && mSelectedRefIndex >= 0) {
            setEditMode(EditMode::Select);
            break;
        }
        QWidget::keyPressEvent(event);
        return;
    case Qt::Key_W:
        if (!flyingRightDrag && mSelectedRefIndex >= 0) {
            setEditMode(EditMode::Move);
            break;
        }
        cameraPos += forward * moveSpeed;
        break;
    case Qt::Key_E:
        if (!flyingRightDrag && mSelectedRefIndex >= 0) {
            setEditMode(EditMode::Rotate);
            break;
        }
        QWidget::keyPressEvent(event);
        return;
    case Qt::Key_R:
        if (!flyingRightDrag && mSelectedRefIndex >= 0) {
            setEditMode(EditMode::Scale);
            break;
        }
        QWidget::keyPressEvent(event);
        return;
    case Qt::Key_S:
        cameraPos -= forward * moveSpeed;
        break;
    case Qt::Key_A:
        cameraPos -= right * moveSpeed;
        break;
    case Qt::Key_D:
        cameraPos += right * moveSpeed;
        break;
    case Qt::Key_Home:
        cameraPos = QVector3D(0.0f, 0.0f, 0.0f);
        rotationX = 0.0f;
        rotationY = 0.0f;
        zoom = 1.0f;
        break;
    case Qt::Key_T: // Top-down view (CKShortcuts::TopDown)
        rotationX = 90.0f;
        rotationY = 0.0f;
        break;
    case Qt::Key_Y: // Cycle preset camera angles (CKShortcuts::CycleView)
        if (qFuzzyCompare(rotationX, 0.0f) && qFuzzyCompare(rotationY, 0.0f)) {
            rotationX = 45.0f;
            rotationY = 45.0f;
        } else if (rotationX == 45.0f && rotationY == 45.0f) {
            rotationX = 0.0f;
            rotationY = 90.0f;
        } else if (qFuzzyCompare(rotationX, 0.0f) && rotationY == 90.0f) {
            rotationX = 90.0f;
            rotationY = 0.0f;
        } else {
            rotationX = 0.0f;
            rotationY = 0.0f;
        }
        break;
    case Qt::Key_M: // Toggle markers (CKShortcuts::ToggleMarkers)
        hierarchyVisible = !hierarchyVisible;
        if (mainSplitter->count() > 1) {
            mainSplitter->widget(1)->setVisible(hierarchyVisible);
        }
        break;
    case Qt::Key_G: // Toggle grid snap
        setGridSnap(!mSnapToGrid, static_cast<float>(mSnapGridSize));
        break;
    case Qt::Key_F: // Drop selection to ground (parity.md §4.4)
        if (!m_firstPersonMode && mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size())
            dropSelectedToGround();
        break;
    case Qt::Key_Delete:
        emit deleteSelectionRequested();
        break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size()) {
            emit refDoubleClicked(cellReferences[mSelectedRefIndex].baseFormId, cellReferences[mSelectedRefIndex].dataIndex);
        }
        break;
    }
    updateCamera();
}

void NifViewportWidget::keyReleaseEvent(QKeyEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void NifViewportWidget::focusOutEvent(QFocusEvent* event)
{
    if (tryRuntimeEventFilter(event)) {
        return;
    }
    QWidget::focusOutEvent(event);
}

bool NifViewportWidget::tryRuntimeEventFilter(QEvent* event)
{
    if (!m_runtimeEventFilter || !event)
        return false;
    if (event == m_declinedRuntimeEvent) {
        m_declinedRuntimeEvent = nullptr;
        return false;
    }
    if (m_runtimeEventFilter(event))
        return true;
    return false;
}

bool NifViewportWidget::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == glWidget && event) {
        if (m_runtimeEventFilter) {
            const QEvent::Type t = event->type();
            if (t == QEvent::KeyPress || t == QEvent::KeyRelease
                || t == QEvent::MouseButtonPress || t == QEvent::MouseButtonRelease
                || t == QEvent::MouseButtonDblClick || t == QEvent::MouseMove
                || t == QEvent::Wheel || t == QEvent::FocusIn || t == QEvent::FocusOut)
            {
                if (m_runtimeEventFilter(event)) {
                    m_declinedRuntimeEvent = nullptr;
                    return true;
                }
                m_declinedRuntimeEvent = event;
            }
        }
        if (m_firstPersonMode) {
            return QWidget::eventFilter(obj, event);
        }
        if (event->type() == QEvent::KeyPress) {
            QKeyEvent* ke = static_cast<QKeyEvent*>(event);
            if (ke->modifiers() & Qt::ControlModifier) {
                if (ke->key() == Qt::Key_D) {
                    emit duplicateSelectionRequested();
                    return true;
                }
                return QWidget::eventFilter(obj, event);
            }
            if (ke->key() == Qt::Key_F || ke->key() == Qt::Key_G || ke->key() == Qt::Key_Delete ||
                ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                keyPressEvent(ke);
                return true;
            }
        }
        else if (event->type() == QEvent::MouseButtonDblClick) {
            auto* me = static_cast<QMouseEvent*>(event);
            mouseDoubleClickEvent(me);
            return true;
        }
        else if (event->type() == QEvent::DragEnter) {
            auto* de = static_cast<QDragEnterEvent*>(event);
            dragEnterEvent(de);
            return true;
        }
        else if (event->type() == QEvent::DragMove) {
            auto* dm = static_cast<QDragMoveEvent*>(event);
            dragMoveEvent(dm);
            return true;
        }
        else if (event->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(event);
            dropEvent(de);
            return true;
        }
    }
    return QWidget::eventFilter(obj, event);
}

void NifViewportWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const gizmo::ViewTransform t = currentViewTransform();
        const int refIdx = pickRefMarker(event->pos(), t);
        if (refIdx >= 0 && refIdx < cellReferences.size()) {
            emit refDoubleClicked(cellReferences[refIdx].baseFormId, cellReferences[refIdx].dataIndex);
            return;
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void NifViewportWidget::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasFormat(QStringLiteral("application/x-openck-record"))) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void NifViewportWidget::dragMoveEvent(QDragMoveEvent* event)
{
    if (event->mimeData()->hasFormat(QStringLiteral("application/x-openck-record"))) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void NifViewportWidget::dropEvent(QDropEvent* event)
{
    if (event->mimeData()->hasFormat(QStringLiteral("application/x-openck-record"))) {
        QByteArray data = event->mimeData()->data(QStringLiteral("application/x-openck-record"));
        QDataStream stream(&data, QIODevice::ReadOnly);
        qint32 typeId = 0;
        quint32 formId = 0;
        QString editorId;
        stream >> typeId >> formId >> editorId;

        const gizmo::ViewTransform t = currentViewTransform();
        const QPoint dropPoint = event->position().toPoint();
        const gizmo::PickRay ray = gizmo::pickRay(t, QPointF(dropPoint));

        QVector3D dropPos(0.0f, 0.0f, 0.0f);
        if (m_terrain.hasTerrain) {
            float zPlane = m_terrain.baseHeight;
            if (std::abs(ray.direction.z()) > 1e-4f) {
                float s = (zPlane - ray.origin.z()) / ray.direction.z();
                if (s > 0.0f) {
                    QVector3D hit = ray.origin + ray.direction * s;
                    hit.setZ(terrainHeightAt(hit.x(), hit.y(), hit.z()));
                    dropPos = hit;
                } else {
                    dropPos = ray.origin + ray.direction * 500.0f;
                    dropPos.setZ(terrainHeightAt(dropPos.x(), dropPos.y(), 0.0f));
                }
            }
        } else if (std::abs(ray.direction.z()) > 1e-4f) {
            float s = -ray.origin.z() / ray.direction.z();
            if (s > 0.0f) {
                dropPos = ray.origin + ray.direction * s;
            } else {
                dropPos = ray.origin + ray.direction * 500.0f;
            }
        } else {
            dropPos = ray.origin + ray.direction * 500.0f;
        }

        event->acceptProposedAction();
        emit objectDroppedIntoCell(formId, editorId, dropPos);
    }
}

void NifViewportWidget::clearSelection()
{
    mSelectedRefIndex = -1;
    mSelectedRefIndices.clear();
    mHoverRefIndex = -1;
    mGizmoDragging = false;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::updateCamera()
{
    glWidget->update();
    updateCoordinateReadout();
}

void NifViewportWidget::nudgeCamera(float dx, float dy, float dz)
{
    cameraPos += QVector3D(dx, dy, dz);
    updateCamera();
}

void NifViewportWidget::orbitCamera(float pitchDeltaDeg, float yawDeltaDeg)
{
    rotationX = qBound(-179.0f, rotationX + pitchDeltaDeg, 179.0f);
    rotationY += yawDeltaDeg;
    // Keep the readout from drifting unboundedly on long sessions.
    if (rotationY > 360.0f)
        rotationY -= 360.0f;
    else if (rotationY < -360.0f)
        rotationY += 360.0f;
    updateCamera();
}

void NifViewportWidget::zoomCamera(float factor)
{
    zoom = qBound(0.05f, zoom * factor, 64.0f);
    updateCamera();
}

void NifViewportWidget::resetCamera()
{
    rotationX = -60.0f;
    rotationY = -45.0f;
    zoom = 1.0f;
    cameraPos = QVector3D(0.0f, 0.0f, 0.0f);
    updateCamera();
}

void NifViewportWidget::setFreeCameraPose(const QVector3D& gameUnitsPos, float yawRadians, float pitchRadians)
{
    constexpr float kRadToDeg = 57.29577951308232f;
    cameraPos = gameUnitsPos;
    rotationY = -yawRadians * kRadToDeg;
    rotationX = qBound(-89.0f, pitchRadians * kRadToDeg, 89.0f);
    updateCamera();
    if (glWidget)
        glWidget->update();
}

float NifViewportWidget::freeCameraYawRadians() const
{
    constexpr float kDegToRad = 0.017453292519943295f;
    return -rotationY * kDegToRad;
}

float NifViewportWidget::freeCameraPitchRadians() const
{
    constexpr float kDegToRad = 0.017453292519943295f;
    return rotationX * kDegToRad;
}


QString NifViewportWidget::coordinateReadout() const
{
    return m_coordLabel ? m_coordLabel->text() : QString();
}
void NifViewportWidget::updateCoordinateReadout()
{
    if (!m_coordLabel) return;

    QString text = tr("Cam (%1, %2, %3)")
        .arg(cameraPos.x(), 0, 'f', 1)
        .arg(cameraPos.y(), 0, 'f', 1)
        .arg(cameraPos.z(), 0, 'f', 1);
    if (mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size())
    {
        const QVector3D& p = cellReferences[mSelectedRefIndex].position;
        text += tr("   Ref (%1, %2, %3)")
            .arg(p.x(), 0, 'f', 1)
            .arg(p.y(), 0, 'f', 1)
            .arg(p.z(), 0, 'f', 1);
    }
    else
    {
        text += tr("   Ref (-)");
    }
    m_coordLabel->setText(text);
}

void NifViewportWidget::toggleHierarchy()
{
    hierarchyVisible = !hierarchyVisible;
    if (mainSplitter->count() > 1) {
        mainSplitter->widget(1)->setVisible(hierarchyVisible);
    }
    glWidget->update();
}

void NifViewportWidget::buildHierarchyTree()
{
    hierarchyTree->clear();
    nodeCumulativeTransforms.clear();
    selectedNode = nullptr;
    nodeInfoLabel->setText(tr("No node selected"));

    if (!nifParser || !nifParser->getRoot()) return;

    QMatrix4x4 identity;
    populateTreeItem(nullptr, nifParser->getRoot(), identity);
    hierarchyTree->expandAll();
}

void NifViewportWidget::populateTreeItem(QTreeWidgetItem* parentItem, Nif::Node* node, const QMatrix4x4& parentTransform)
{
    if (!node) return;

    QMatrix4x4 localTransform = node->transform.localMatrix();

    QMatrix4x4 cumulativeTransform = parentTransform * localTransform;
    nodeCumulativeTransforms[node] = cumulativeTransform;

    auto* item = new QTreeWidgetItem();
    item->setText(0, node->name.isEmpty() ? tr("<unnamed>") : node->name);
    item->setData(0, Qt::UserRole, QVariant::fromValue(reinterpret_cast<quintptr>(node)));

    for (const auto& shape : node->shapes) {
        auto* shapeItem = new QTreeWidgetItem();
        shapeItem->setText(0, shape.name.isEmpty() ? tr("<shape>") : shape.name);
        shapeItem->setData(0, Qt::UserRole, QVariant::fromValue(static_cast<quintptr>(0)));
        item->addChild(shapeItem);
    }

    for (auto* child : node->children) {
        populateTreeItem(item, child, cumulativeTransform);
    }

    if (parentItem) {
        parentItem->addChild(item);
    } else {
        hierarchyTree->addTopLevelItem(item);
    }
}

void NifViewportWidget::updateNodeMetadata()
{
    if (!selectedNode) {
        nodeInfoLabel->setText(tr("No node selected"));
        return;
    }

    int shapeCount = selectedNode->shapes.size();
    int childCount = selectedNode->children.size();
    const Nif::Vector3 pos = selectedNode->transform.position;

    QString info = QString("Name: %1\nShapes: %2\nPosition: (%3, %4, %5)\nChildren: %6")
        .arg(selectedNode->name.isEmpty() ? tr("<unnamed>") : selectedNode->name)
        .arg(shapeCount)
        .arg(pos.x, 0, 'f', 3)
        .arg(pos.y, 0, 'f', 3)
        .arg(pos.z, 0, 'f', 3)
        .arg(childCount);

    nodeInfoLabel->setText(info);
}

void NifViewportWidget::drawNodeAxis(const QMatrix4x4& mvp)
{
    if (!selectedNode || !nodeCumulativeTransforms.contains(selectedNode)) return;

    const QMatrix4x4& nodeWorld = nodeCumulativeTransforms[selectedNode];
    const float axisLen = 3.0f;

    QVector3D origin = nodeWorld * QVector3D(0, 0, 0);
    QVector3D xEnd = nodeWorld * QVector3D(axisLen, 0, 0);
    QVector3D yEnd = nodeWorld * QVector3D(0, axisLen, 0);
    QVector3D zEnd = nodeWorld * QVector3D(0, 0, axisLen);

    QVector<OverlayVertex> rVerts;
    rVerts.append({origin, QVector3D(1.0f, 0.0f, 0.0f)});
    rVerts.append({xEnd, QVector3D(1.0f, 0.0f, 0.0f)});
    m_nodeAxisVBO_R.build(rVerts, GL_LINES);

    QVector<OverlayVertex> gVerts;
    gVerts.append({origin, QVector3D(0.0f, 1.0f, 0.0f)});
    gVerts.append({yEnd, QVector3D(0.0f, 1.0f, 0.0f)});
    m_nodeAxisVBO_G.build(gVerts, GL_LINES);

    QVector<OverlayVertex> bVerts;
    bVerts.append({origin, QVector3D(0.0f, 0.0f, 1.0f)});
    bVerts.append({zEnd, QVector3D(0.0f, 0.0f, 1.0f)});
    m_nodeAxisVBO_B.build(bVerts, GL_LINES);

    glLineWidth(3.0f);
    glDisable(GL_DEPTH_TEST);

    m_nodeAxisVBO_R.draw(m_overlayShader, mvp);
    m_nodeAxisVBO_G.draw(m_overlayShader, mvp);
    m_nodeAxisVBO_B.draw(m_overlayShader, mvp);

    glLineWidth(1.0f);
    glEnable(GL_DEPTH_TEST);
}

void NifViewportWidget::setupAnimToolbar()
{
    animToolbar = new QWidget(this);
    auto* animLayout = new QHBoxLayout(animToolbar);
    animLayout->setContentsMargins(4, 2, 4, 2);
    animLayout->setSpacing(4);

    animPlayBtn = new QPushButton(tr("\u25B6"), animToolbar);
    animPlayBtn->setToolTip(tr("Play / Pause"));
    animPlayBtn->setCheckable(true);
    animPlayBtn->setFixedWidth(30);
    animLayout->addWidget(animPlayBtn);

    animStopBtn = new QPushButton(tr("\u23F9"), animToolbar);
    animStopBtn->setToolTip(tr("Stop"));
    animStopBtn->setFixedWidth(30);
    animLayout->addWidget(animStopBtn);

    animLoopBtn = new QPushButton(tr("\U0001F501"), animToolbar);
    animLoopBtn->setToolTip(tr("Toggle Loop"));
    animLoopBtn->setCheckable(true);
    animLoopBtn->setChecked(true);
    animLoopBtn->setFixedWidth(30);
    animLayout->addWidget(animLoopBtn);

    animClipLabel = new QLabel(tr("Clip:"), animToolbar);
    animLayout->addWidget(animClipLabel);

    animClipCombo = new QComboBox(animToolbar);
    animClipCombo->setMinimumWidth(100);
    animLayout->addWidget(animClipCombo);

    animTimeline = new QSlider(Qt::Horizontal, animToolbar);
    animTimeline->setRange(0, 1000);
    animTimeline->setValue(0);
    animLayout->addWidget(animTimeline, 1);

    animTimeLabel = new QLabel(tr("0:00 / 0:00"), animToolbar);
    animTimeLabel->setMinimumWidth(80);
    animLayout->addWidget(animTimeLabel);

    animSpeedCombo = new QComboBox(animToolbar);
    animSpeedCombo->addItems({"0.25x", "0.5x", "1x", "2x", "4x"});
    animSpeedCombo->setCurrentIndex(2);
    animSpeedCombo->setToolTip(tr("Playback Speed"));
    animLayout->addWidget(animSpeedCombo);

    animBlendToolbar = new QWidget(this);
    auto* blendLayout = new QHBoxLayout(animBlendToolbar);
    blendLayout->setContentsMargins(4, 2, 4, 2);
    blendLayout->setSpacing(4);

    auto* blendClipLbl = new QLabel(tr("Blend:"), animBlendToolbar);
    blendLayout->addWidget(blendClipLbl);

    animBlendClipCombo = new QComboBox(animBlendToolbar);
    animBlendClipCombo->setMinimumWidth(100);
    animBlendClipCombo->addItem(tr("(none)"));
    blendLayout->addWidget(animBlendClipCombo);

    auto* weightLbl = new QLabel(tr("Weight:"), animBlendToolbar);
    blendLayout->addWidget(weightLbl);

    animBlendWeightSlider = new QSlider(Qt::Horizontal, animBlendToolbar);
    animBlendWeightSlider->setRange(0, 100);
    animBlendWeightSlider->setValue(0);
    animBlendWeightSlider->setToolTip(tr("Blend Weight"));
    blendLayout->addWidget(animBlendWeightSlider, 1);

    animBlendWeightLabel = new QLabel(tr("0%"), animBlendToolbar);
    animBlendWeightLabel->setMinimumWidth(30);
    blendLayout->addWidget(animBlendWeightLabel);

    animToolbar->setVisible(false);
    animBlendToolbar->setVisible(false);

    auto* mainLayout = qobject_cast<QVBoxLayout*>(layout());
    if (mainLayout) {
        int toolbarIdx = mainLayout->indexOf(mainLayout->itemAt(0)->widget());
        mainLayout->insertWidget(toolbarIdx + 1, animToolbar);
        mainLayout->insertWidget(toolbarIdx + 2, animBlendToolbar);
    }

    connect(animPlayBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (!animState) return;
        if (checked) {
            animState->play();
            animPlayBtn->setText("\u23F8");
        } else {
            animState->pause();
            animPlayBtn->setText("\u25B6");
        }
    });

    connect(animStopBtn, &QPushButton::clicked, this, [this]() {
        if (!animState) return;
        animState->stop();
        animPlayBtn->setChecked(false);
        animPlayBtn->setText("\u25B6");
        animTimeline->setValue(0);
        animTimeLabel->setText(formatAnimTime(0) + " / " + formatAnimTime(animState->duration()));
        glWidget->update();
    });

    connect(animLoopBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (!animState) return;
        animState->setLooping(checked);
    });

    connect(animSpeedCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!animState) return;
        float speeds[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
        animState->setSpeed(speeds[qBound(0, index, 4)]);
    });

    connect(animClipCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!animState || index < 0) return;
        animState->setClip(animClipCombo->currentText());
        float dur = animState->duration();
        animTimeLabel->setText(formatAnimTime(0) + " / " + formatAnimTime(dur));
        animTimeline->setValue(0);
        glWidget->update();
    });

    connect(animTimeline, &QSlider::sliderPressed, this, [this]() {
        animDraggingSlider = true;
    });

    connect(animTimeline, &QSlider::sliderReleased, this, [this]() {
        animDraggingSlider = false;
        if (!animState) return;
        float t = (animTimeline->value() / 1000.0f) * animState->duration();
        animState->setCurrentTime(t);
        glWidget->update();
    });

    connect(animState, &NifAnimationState::timeChanged, this, [this](float time) {
        if (animDraggingSlider) return;
        float dur = animState->duration();
        int sliderVal = (dur > 0.0f) ? static_cast<int>((time / dur) * 1000.0f) : 0;
        animTimeline->blockSignals(true);
        animTimeline->setValue(sliderVal);
        animTimeline->blockSignals(false);
        animTimeLabel->setText(formatAnimTime(time) + " / " + formatAnimTime(dur));
        glWidget->update();
    });

    connect(animState, &NifAnimationState::animationFinished, this, [this]() {
        animPlayBtn->setChecked(false);
        animPlayBtn->setText("\u25B6");
    });

    connect(animState, &NifAnimationState::stateChanged, this, [this](NifAnimationState::PlayState state) {
        if (state == NifAnimationState::Stopped) {
            animPlayBtn->setChecked(false);
            animPlayBtn->setText("\u25B6");
        }
    });

    connect(animBlendClipCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!animState) return;
        if (index <= 0) {
            animState->setBlendClip(QString());
            animState->resetCrossfade();
            animBlendWeightSlider->setValue(0);
            animBlendWeightLabel->setText(tr("0%"));
        } else {
            animState->setBlendAnimation(nifAnimData);
            animState->setBlendClip(animBlendClipCombo->currentText());
        }
        glWidget->update();
    });

    connect(animBlendWeightSlider, &QSlider::valueChanged, this, [this](int value) {
        if (!animState) return;
        float w = value / 100.0f;
        animState->setBlendWeight(w);
        animBlendWeightLabel->setText(QString("%1%").arg(value));
        glWidget->update();
    });
}

QString NifViewportWidget::formatAnimTime(float seconds) const
{
    int totalSec = static_cast<int>(seconds);
    int min = totalSec / 60;
    int sec = totalSec % 60;
    return QString("%1:%2").arg(min).arg(sec, 2, 10, QChar('0'));
}

void NifViewportWidget::initAnimationState()
{
    if (!nifParser) {
        animToolbar->setVisible(false);
        animBlendToolbar->setVisible(false);
        return;
    }

    int clipCount = nifParser->getAnimationClipCount();
    if (clipCount <= 0) {
        animToolbar->setVisible(false);
        animBlendToolbar->setVisible(false);
        return;
    }

    // Build a NifAnimation from parser data
    delete nifAnimData;
    nifAnimData = new NifAnimation();
    nifAnimData->name = QFileInfo(currentNifFile).baseName();

    // Walk the node tree to build animation clips with populated keyframe channels
    struct NodeAnimInfo {
        QString boneName;
        QVector<Nif::NiKeyframeController> controllers;
    };
    QVector<NodeAnimInfo> nodeAnims;

    std::function<void(Nif::Node*)> collectNodeAnims = [&](Nif::Node* node) {
        if (!node) return;
        if (node->hasAnimation && !node->animations.isEmpty()) {
            NodeAnimInfo info;
            info.boneName = node->name;
            info.controllers = node->animations;
            nodeAnims.append(info);
        }
        for (auto* child : node->children) {
            collectNodeAnims(child);
        }
    };

    collectNodeAnims(nifParser->getRoot());

    if (!nodeAnims.isEmpty()) {
        AnimClip clip;
        clip.name = QFileInfo(currentNifFile).baseName();
        clip.duration = nifParser->getAnimationDuration();

        for (const auto& na : nodeAnims) {
            for (const auto& ctrl : na.controllers) {
                if (ctrl.keyframes.isEmpty()) continue;

                AnimChannel channel;
                channel.boneName = na.boneName;
                channel.type = ctrl.clipName.isEmpty() ? "transform" : ctrl.clipName;
                channel.duration = 0;

                for (const auto& tk : ctrl.keyframes) {
                    AnimKeyframe kf;
                    kf.time = tk.time;
                    kf.tx = tk.translation.x;
                    kf.ty = tk.translation.y;
                    kf.tz = tk.translation.z;
                    // Convert quaternion to Euler angles
                    float qw = tk.rotation.w, qx = tk.rotation.x, qy = tk.rotation.y, qz = tk.rotation.z;
                    kf.rx = std::atan2(2.0f * (qw * qx + qy * qz), 1.0f - 2.0f * (qx * qx + qy * qy));
                    kf.ry = std::asin(qMax(-1.0f, qMin(1.0f, 2.0f * (qw * qy - qz * qx))));
                    kf.rz = std::atan2(2.0f * (qw * qz + qx * qy), 1.0f - 2.0f * (qy * qy + qz * qz));
                    // Keep the source quaternion so the player slerps (§8.2).
                    kf.qw = qw; kf.qx = qx; kf.qy = qy; kf.qz = qz;
                    kf.hasQuat = true;
                    channel.keyframes.append(kf);
                    if (kf.time > channel.duration) channel.duration = kf.time;
                }

                clip.channels.append(channel);
            }
        }

        nifAnimData->clips.append(clip);
    } else {
        // Fallback: create empty clips for NIF files without animation controllers
        for (int c = 0; c < clipCount; ++c) {
            AnimClip clip;
            clip.name = nifParser->getAnimationClipName(c);
            clip.duration = nifParser->getAnimationDuration();
            nifAnimData->clips.append(clip);
        }
    }

    // Populate clip combo
    animClipCombo->blockSignals(true);
    animClipCombo->clear();
    for (int c = 0; c < clipCount; ++c) {
        animClipCombo->addItem(nifParser->getAnimationClipName(c));
    }
    animClipCombo->setCurrentIndex(0);
    animClipCombo->blockSignals(false);

    animBlendClipCombo->blockSignals(true);
    animBlendClipCombo->clear();
    animBlendClipCombo->addItem(tr("(none)"));
    for (int c = 0; c < clipCount; ++c) {
        animBlendClipCombo->addItem(nifParser->getAnimationClipName(c));
    }
    animBlendClipCombo->setCurrentIndex(0);
    animBlendClipCombo->blockSignals(false);

    animBlendWeightSlider->setValue(0);
    animBlendWeightLabel->setText(tr("0%"));

    animState->setBlendAnimation(nifAnimData);
    animState->setBlendWeight(0.0f);

    float dur = animState->duration();
    animTimeLabel->setText(formatAnimTime(0) + " / " + formatAnimTime(dur));
    animTimeline->setValue(0);
    animPlayBtn->setChecked(false);
    animPlayBtn->setText("\u25B6");
    animLoopBtn->setChecked(true);
    animSpeedCombo->setCurrentIndex(2);
    animState->setLooping(true);
    animState->setSpeed(1.0f);

    animToolbar->setVisible(true);
    animBlendToolbar->setVisible(true);
}

void NifViewportWidget::applyAnimationFrame()
{
    if (!animState || animState->state() == NifAnimationState::Stopped) return;
    if (!nifParser || !nifParser->getRoot()) return;

    QVector<TransformKeyframe> frames = animState->getCurrentFrame();
    if (frames.isEmpty()) return;

    QMap<QString, TransformKeyframe> frameMap;
    for (const auto& f : frames) {
        frameMap[f.nodeName] = f;
    }

    // Recompute cumulative transforms with animation overrides
    nodeCumulativeTransforms.clear();

    std::function<void(Nif::Node*, const QMatrix4x4&)> computeAnimTransforms =
        [&](Nif::Node* node, const QMatrix4x4& parentTransform) {
        if (!node) return;

        QMatrix4x4 localTransform = node->transform.localMatrix();

        if (frameMap.contains(node->name)) {
            const TransformKeyframe& f = frameMap[node->name];
            QMatrix4x4 animLocal;
            animLocal.translate(f.tx, f.ty, f.tz);
            if (f.hasQuat) {
                // Quaternion-correct rotation (§8.2): no Euler round-trip.
                animLocal.rotate(QQuaternion(f.qw, f.qx, f.qy, f.qz));
            } else {
                animLocal.rotate(f.rz * 180.0f / 3.14159265f, 0.0f, 0.0f, 1.0f);
                animLocal.rotate(f.ry * 180.0f / 3.14159265f, 0.0f, 1.0f, 0.0f);
                animLocal.rotate(f.rx * 180.0f / 3.14159265f, 1.0f, 0.0f, 0.0f);
            }
            animLocal.scale(f.sx, f.sy, f.sz);
            localTransform = animLocal;
        }

        QMatrix4x4 cumulativeTransform = parentTransform * localTransform;
        nodeCumulativeTransforms[node] = cumulativeTransform;

        for (auto child : node->children) {
            computeAnimTransforms(child, cumulativeTransform);
        }
    };

    computeAnimTransforms(nifParser->getRoot(), QMatrix4x4());

    // Transform rest-pose vertices by animated cumulative transforms.
    // Skinned shapes blend per-vertex bone palettes instead (§8.1); with GPU
    // skinning they are deformed in the vertex shader from the rest vertices
    // already in the VBO, so only the palettes change.
    QVector<bool> normalTransformed(normals.size(), false);
    bool cpuChanged = false;
    for (int s = 0; s < shapeIndexRanges.size(); ++s) {
        if (s >= shapeOwnerNode.size()) continue;
        Nif::Node* ownerNode = shapeOwnerNode[s];
        if (!ownerNode || !nodeCumulativeTransforms.contains(ownerNode)) continue;
        const QMatrix4x4& animXform = nodeCumulativeTransforms[ownerNode];

        if (s < shapeSkinWeights.size() && !shapeSkinWeights[s].isEmpty()
            && s < shapeSkinBones.size() && !shapeSkinBones[s].isEmpty()
            && s < shapeVertexRanges.size()) {
            if (gpuSkinnable(s)) {
                computeSkinPalettes(s, animXform);
                continue;
            }
            if (s < shapeSkinPalettes.size())
                shapeSkinPalettes[s].clear();
            applySkinnedShape(s, animXform, normalTransformed);
            cpuChanged = true;
            continue;
        }

        const int start = shapeIndexRanges[s].first;
        const int count = shapeIndexRanges[s].second - shapeIndexRanges[s].first;

        for (int i = 0; i < count; ++i) {
            unsigned int vi = indices[start + i];
            if (vi >= static_cast<unsigned int>(restVertices.size())) continue;
            vertices[vi] = animXform * restVertices[vi];
        }

        QMatrix3x3 normalMat = animXform.normalMatrix();
        const float* m = normalMat.constData();
        for (int vi = start; vi < start + count; ++vi) {
            if (vi >= indices.size()) break;
            unsigned int idx = indices[vi];
            if (idx >= static_cast<unsigned int>(restNormals.size())) continue;
            if (normalTransformed[idx]) continue;
            normalTransformed[idx] = true;
            QVector3D n = restNormals[idx];
            normals[idx] = QVector3D(
                m[0] * n.x() + m[1] * n.y() + m[2] * n.z(),
                m[3] * n.x() + m[4] * n.y() + m[5] * n.z(),
                m[6] * n.x() + m[7] * n.y() + m[8] * n.z()
            ).normalized();
        }
        cpuChanged = true;
    }
    if (cpuChanged)
        m_meshDirty = true;
}

bool NifViewportWidget::gpuSkinnable(int shapeIdx) const
{
    if (!gpuSkinning) return false;
    if (shapeIdx < 0 || shapeIdx >= shapeSkinBones.size()
        || shapeIdx >= shapeSkinWeights.size()
        || shapeIdx >= shapeVertexRanges.size())
        return false;
    if (shapeSkinBones[shapeIdx].isEmpty() || shapeSkinWeights[shapeIdx].isEmpty())
        return false;
    return shapeSkinBones[shapeIdx].size() <= kMaxGpuBones;
}

void NifViewportWidget::computeSkinPalettes(int shapeIdx, const QMatrix4x4& ownerXform)
{
    const QVector<ShapeSkinBone>& bones = shapeSkinBones[shapeIdx];
    QVector<QMatrix4x4> pal(bones.size());
    for (int b = 0; b < bones.size(); ++b) {
        if (bones[b].bone && nodeCumulativeTransforms.contains(bones[b].bone))
            pal[b] = ownerXform * nodeCumulativeTransforms[bones[b].bone] * bones[b].bindInverse;
        else
            pal[b] = ownerXform;   // unresolved bone -> rigid under the owner
    }
    if (shapeIdx < shapeSkinPalettes.size())
        shapeSkinPalettes[shapeIdx] = pal;
}

void NifViewportWidget::setGpuSkinningEnabled(bool on)
{
    if (gpuSkinning == on) return;
    gpuSkinning = on;
    m_meshDirty = true;   // VBO vertex source + attributes change
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setWireframeMode(bool enabled)
{
    if (wireframeMode == enabled) return;
    wireframeMode = enabled;
    auto* btn = findChild<QPushButton*>("wireframeBtn");
    if (btn && btn->isChecked() != enabled) btn->setChecked(enabled);
    if (glWidget) glWidget->update();
    emit displayFlagsChanged();
}

void NifViewportWidget::setGridEnabled(bool enabled)
{
    if (gridEnabled == enabled) return;
    gridEnabled = enabled;
    m_gridVBO.dirty = true;
    auto* btn = findChild<QPushButton*>("gridBtn");
    if (btn && btn->isChecked() != enabled) btn->setChecked(enabled);
    auto* act = findChild<QAction*>("gridAction");
    if (act && act->isChecked() != enabled) act->setChecked(enabled);
    if (glWidget) glWidget->update();
    emit displayFlagsChanged();
}

void NifViewportWidget::setGridHeight(float height)
{
    if (qFuzzyCompare(mGridHeight, height)) return;
    mGridHeight = height;
    m_gridVBO.dirty = true;
    if (glWidget) glWidget->update();
}

void NifViewportWidget::setBoundsEnabled(bool enabled)
{
    if (boundsEnabled == enabled) return;
    boundsEnabled = enabled;
    m_bboxVBO.dirty = true;
    auto* btn = findChild<QPushButton*>("boundsBtn");
    if (btn && btn->isChecked() != enabled) btn->setChecked(enabled);
    if (glWidget) glWidget->update();
    emit displayFlagsChanged();
}

void NifViewportWidget::setCollisionEnabled(bool enabled)
{
    if (collisionEnabled == enabled) return;
    collisionEnabled = enabled;
    auto* btn = findChild<QPushButton*>("collisionBtn");
    if (btn && btn->isChecked() != enabled) btn->setChecked(enabled);
    if (glWidget) glWidget->update();
    emit displayFlagsChanged();
}

void NifViewportWidget::setSkyEnabled(bool enabled)
{
    if (m_skyEnabled == enabled) return;
    m_skyEnabled = enabled;
    if (glWidget) glWidget->update();
    emit displayFlagsChanged();
}

void NifViewportWidget::applySkinnedShape(int s, const QMatrix4x4& ownerXform,
                                          QVector<bool>& normalTransformed)
{
    static_assert(sizeof(QVector3D) == 3 * sizeof(float),
                  "QVector3D must stay tightly packed for the skinning core");

    const int vOffset = shapeVertexRanges[s].first;
    const int vCount = shapeVertexRanges[s].second;
    const QVector<ShapeSkinBone>& bones = shapeSkinBones[s];
    const QVector<ShapeSkinWeight>& weights = shapeSkinWeights[s];
    if (vCount <= 0 || vOffset < 0 || vOffset + vCount > restVertices.size()
        || vOffset + vCount > restNormals.size())
        return;

    // Row-major palettes for the shared CPU blend core (QMatrix4x4 stores
    // column-major, so transpose while copying). Palette = animated bone
    // world * rest-world inverse; a missing animated transform degrades to
    // identity, keeping the rest offset.
    QVector<float> palettes(static_cast<int>(bones.size()) * 16, 0.0f);
    QVector<float> normalPalettes(static_cast<int>(bones.size()) * 9, 0.0f);
    for (int b = 0; b < bones.size(); ++b) {
        QMatrix4x4 palette;
        if (bones[b].bone && nodeCumulativeTransforms.contains(bones[b].bone))
            palette = nodeCumulativeTransforms[bones[b].bone] * bones[b].bindInverse;
        const float* colMajor = palette.constData();
        float* rowMajor = palettes.data() + b * 16;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                rowMajor[i * 4 + j] = colMajor[j * 4 + i];
        const QMatrix3x3 normalMat = palette.normalMatrix();
        const float* ncolMajor = normalMat.constData();
        float* nrowMajor = normalPalettes.data() + b * 9;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                nrowMajor[i * 3 + j] = ncolMajor[j * 3 + i];
    }

    QVector<Nif::SkinVertexWeight> influences;
    influences.reserve(weights.size());
    for (const auto& w : weights) {
        if (w.localVertex < 0 || w.bone < 0 || w.weight <= 0.0f)
            continue;
        Nif::SkinVertexWeight inf;
        inf.vertex = static_cast<quint32>(w.localVertex);
        inf.bone = static_cast<quint32>(w.bone);
        inf.weight = w.weight;
        influences.append(inf);
    }

    // Blend in shape-local space through the shared core, then apply the
    // owner transform on top — identical to the rigid path.
    QVector<QVector3D> localPos(vCount);
    QVector<QVector3D> localNrm(vCount);
    Nif::blendSkinnedLocal(
        reinterpret_cast<const float*>(restVertices.constData() + vOffset),
        reinterpret_cast<const float*>(restNormals.constData() + vOffset),
        vCount,
        reinterpret_cast<const float(*)[16]>(palettes.constData()),
        reinterpret_cast<const float(*)[9]>(normalPalettes.constData()),
        bones.size(), influences.constData(), influences.size(),
        reinterpret_cast<float*>(localPos.data()),
        reinterpret_cast<float*>(localNrm.data()));

    const QMatrix3x3 ownerNormal = ownerXform.normalMatrix();
    for (int lv = 0; lv < vCount; ++lv) {
        const int vi = vOffset + lv;
        if (vi < 0 || vi >= vertices.size()) continue;
        vertices[vi] = ownerXform * localPos[lv];
        if (vi < normals.size() && !normalTransformed[vi]) {
            normalTransformed[vi] = true;
            const QVector3D& n = localNrm[lv];
            normals[vi] = QVector3D(
                ownerNormal(0, 0) * n.x() + ownerNormal(0, 1) * n.y() + ownerNormal(0, 2) * n.z(),
                ownerNormal(1, 0) * n.x() + ownerNormal(1, 1) * n.y() + ownerNormal(1, 2) * n.z(),
                ownerNormal(2, 0) * n.x() + ownerNormal(2, 1) * n.y() + ownerNormal(2, 2) * n.z()
            ).normalized();
        }
    }
}

void NifViewportWidget::setupParticleToolbar()
{
    m_particleToolbar = new QWidget(this);
    auto* particleLayout = new QHBoxLayout(m_particleToolbar);
    particleLayout->setContentsMargins(4, 2, 4, 2);
    particleLayout->setSpacing(4);

    auto* label = new QLabel(tr("Particles:"), m_particleToolbar);
    particleLayout->addWidget(label);

    m_particlePlayBtn = new QPushButton(tr("\u25B6"), m_particleToolbar);
    m_particlePlayBtn->setToolTip(tr("Play Particles"));
    m_particlePlayBtn->setCheckable(true);
    m_particlePlayBtn->setFixedWidth(30);
    particleLayout->addWidget(m_particlePlayBtn);

    m_particleStopBtn = new QPushButton(tr("\u23F9"), m_particleToolbar);
    m_particleStopBtn->setToolTip(tr("Stop Particles"));
    m_particleStopBtn->setFixedWidth(30);
    particleLayout->addWidget(m_particleStopBtn);

    m_particleToolbar->setVisible(false);

    auto* mainLayout = qobject_cast<QVBoxLayout*>(layout());
    if (mainLayout) {
        int toolbarIdx = mainLayout->indexOf(mainLayout->itemAt(0)->widget());
        mainLayout->insertWidget(toolbarIdx + 1, m_particleToolbar);
    }

    connect(m_particlePlayBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (!m_particleSystem) return;
        if (checked) {
            m_particleSystem->start();
            m_particlePlayBtn->setText("\u23F8");
        } else {
            m_particleSystem->pause();
            m_particlePlayBtn->setText("\u25B6");
        }
        glWidget->update();
    });

    connect(m_particleStopBtn, &QPushButton::clicked, this, [this]() {
        if (!m_particleSystem) return;
        m_particleSystem->stop();
        m_particleSystem->reset();
        m_particlePlayBtn->setChecked(false);
        m_particlePlayBtn->setText("\u25B6");
        glWidget->update();
    });
}

void NifViewportWidget::initParticleSystems()
{
    if (m_particleSystem) {
        m_particleSystem->stop();
        m_particleSystem->reset();
    }
    delete m_particleSystem;
    m_particleSystem = nullptr;
    delete m_particleRenderer;
    m_particleRenderer = nullptr;

    if (!nifParser) {
        if (m_particleToolbar) m_particleToolbar->setVisible(false);
        return;
    }

    QList<ParticleSystemData*> systems = ParticleEffectsParser::parse(currentNifFile);
    if (systems.isEmpty()) {
        if (m_particleToolbar) m_particleToolbar->setVisible(false);
        return;
    }

    m_particleSystem = new ParticleSystem(this);
    m_particleSystem->setSettings(systems.first());
    m_particleRenderer = new ParticleRenderer();
    m_particleRenderer->setAdditive(systems.first()->additiveBlending);

    m_particlePlayBtn->setChecked(false);
    m_particlePlayBtn->setText("\u25B6");
    m_particleToolbar->setVisible(true);

    connect(m_particleSystem, &ParticleSystem::updated, this, [this]() {
        glWidget->update();
    });

    ParticleEffectsParser::cleanup(systems);
}

void NifViewportWidget::populateShapePicker()
{
    if (!m_shapePickerCombo) return;
    m_shapePickerCombo->blockSignals(true);
    m_shapePickerCombo->clear();
    for (int s = 0; s < shapeNames.size(); ++s) {
        QString label = shapeNames[s];
        if (label.isEmpty()) {
            label = tr("Shape %1").arg(s);
        }
        m_shapePickerCombo->addItem(label);
    }
    if (selectedShape >= 0 && selectedShape < m_shapePickerCombo->count()) {
        m_shapePickerCombo->setCurrentIndex(selectedShape);
    }
    m_shapePickerCombo->blockSignals(false);
}

void NifViewportWidget::setSelectedShapeByName(const QString& name)
{
    if (name.isEmpty()) return;
    for (int s = 0; s < shapeNames.size(); ++s) {
        QString label = shapeNames[s];
        if (label.isEmpty()) {
            label = tr("Shape %1").arg(s);
        }
        if (label == name) {
            selectedShape = s;
            highlightEnabled = true;
            m_bboxVBO.dirty = true;
            rebuildPivot();
            updatePivotInfo();
            glWidget->update();
            return;
        }
    }
    selectedShape = -1;
    rebuildPivot();
    updatePivotInfo();
    glWidget->update();
}

void NifViewportWidget::rebuildPivot()
{
    bool show = false;
    QVector3D pos;
    float armLen = 1.0f;

    if (mSelectedRefIndex >= 0 && mSelectedRefIndex < cellReferences.size()) {
        pos = cellReferences[mSelectedRefIndex].position;
        armLen = 32.0f;
        show = true;
    } else if (selectedShape >= 0 && selectedShape < shapeBounds.size()) {
        const QVector3D& bmin = shapeBounds[selectedShape].first;
        const QVector3D& bmax = shapeBounds[selectedShape].second;
        pos = (bmin + bmax) * 0.5f;
        const float diag = (bmax - bmin).length();
        armLen = diag > 0.0f ? qMax(0.5f, diag * 0.05f) : 0.5f;
        show = true;
    }

    m_pivotVisible = show;
    m_pivotPosition = pos;
    m_pivotVerts.clear();
    m_pivotVBO.dirty = true;

    if (!show) return;

    m_pivotVerts.reserve(6);
    m_pivotVerts.append({pos, QVector3D(1.0f, 0.2f, 0.2f)});
    m_pivotVerts.append({pos + QVector3D(armLen, 0.0f, 0.0f), QVector3D(1.0f, 0.2f, 0.2f)});
    m_pivotVerts.append({pos, QVector3D(0.2f, 1.0f, 0.2f)});
    m_pivotVerts.append({pos + QVector3D(0.0f, armLen, 0.0f), QVector3D(0.2f, 1.0f, 0.2f)});
    m_pivotVerts.append({pos, QVector3D(0.3f, 0.3f, 1.0f)});
    m_pivotVerts.append({pos + QVector3D(0.0f, 0.0f, armLen), QVector3D(0.3f, 0.3f, 1.0f)});
}

void NifViewportWidget::updatePivotInfo()
{
    if (!m_pivotInfoLabel) return;
    if (!m_pivotVisible) {
        m_pivotInfoLabel->setText(tr("No pivot"));
        return;
    }
    m_pivotInfoLabel->setText(QStringLiteral("Pivot: (%1, %2, %3)")
        .arg(m_pivotPosition.x(), 0, 'f', 3)
        .arg(m_pivotPosition.y(), 0, 'f', 3)
        .arg(m_pivotPosition.z(), 0, 'f', 3));
}

// Integration-test view of the per-viewport cache (see test_viewport_render):
// GL buffers belong to one widget only, so two widgets must map one asset to
// distinct objects.
int NifViewportWidget::cellModelsOnGpu() const
{
    int n = 0;
    for (auto* m : m_cellModelCache) {
        if (m && m->gpuReady) ++n;
    }
    return n;
}

quint64 NifViewportWidget::cellModelHandleFor(const QString& modelPath)
{
    // Loads on demand: this accessor exists for the integration gate below.
    return reinterpret_cast<quint64>(getOrLoadCellModel(modelPath));
}

void NifViewportWidget::setViewportMode(ViewportMode mode)
{
    m_viewportMode = mode;
    const bool isEditor = (mode == ViewportMode::SceneEditor);
    if (m_snapMenuAction) m_snapMenuAction->setVisible(isEditor);
    if (m_meshMenuAction) m_meshMenuAction->setVisible(isEditor);
    if (m_coordLabel) m_coordLabel->setVisible(isEditor);
    updateHintOverlay();
}

void NifViewportWidget::setSnapToGrid(bool enabled)
{
    mSnapToGrid = enabled;
    if (mActionSnapGrid && mActionSnapGrid->isChecked() != enabled)
        mActionSnapGrid->setChecked(enabled);
    updateHintOverlay();
}

void NifViewportWidget::setSnapToAngle(bool enabled)
{
    mSnapToAngle = enabled;
    if (mActionSnapAngle && mActionSnapAngle->isChecked() != enabled)
        mActionSnapAngle->setChecked(enabled);
    updateHintOverlay();
}

void NifViewportWidget::setGridSnap(bool enabled, float step)
{
    mSnapToGrid = enabled;
    if (step > 0.0f && std::isfinite(step)) {
        mSnapGridSize = static_cast<double>(step);
        if (mSnapGridSpin) {
            const QSignalBlocker blocker(mSnapGridSpin);
            mSnapGridSpin->setValue(qBound(mSnapGridSpin->minimum(), mSnapGridSize, mSnapGridSpin->maximum()));
        }
    }
    if (mActionSnapGrid) {
        const QSignalBlocker blocker(mActionSnapGrid);
        mActionSnapGrid->setChecked(enabled);
    }
    updateHintOverlay();
    if (glWidget)
        glWidget->update();
    emit viewportHintMessage(enabled
        ? tr("Grid snap: ON (%1)").arg(mSnapGridSize, 0, 'g', 4)
        : tr("Grid snap: OFF"));
}

void NifViewportWidget::setAngleSnap(bool enabled, float degrees)
{
    mSnapToAngle = enabled;
    if (degrees > 0.0f && std::isfinite(degrees)) {
        mSnapAngleDegrees = degrees;
        mSnapAngleIncrement = qBound(1, qRound(degrees), 180);
        if (mSnapAngleSpin) {
            const QSignalBlocker blocker(mSnapAngleSpin);
            mSnapAngleSpin->setValue(mSnapAngleIncrement);
        }
    }
    if (mActionSnapAngle) {
        const QSignalBlocker blocker(mActionSnapAngle);
        mActionSnapAngle->setChecked(enabled);
    }
    updateHintOverlay();
    if (glWidget)
        glWidget->update();
    emit viewportHintMessage(enabled
        ? tr("Angle snap: ON (%1\u00b0)").arg(mSnapAngleDegrees, 0, 'g', 4)
        : tr("Angle snap: OFF"));
}

bool NifViewportWidget::dropSelectedToGround()
{
    if (m_firstPersonMode || mSelectedRefIndex < 0 || mSelectedRefIndex >= cellReferences.size())
        return false;

    ViewportCellRef& ref = cellReferences[mSelectedRefIndex];
    QVector3D selMin;
    QVector3D selMax;
    if (!computeRefWorldBounds(mSelectedRefIndex, selMin, selMax))
        return false;

    const float bottomOffset = ref.position.z() - selMin.z();
    const float supportEpsilon = 1e-2f;
    bool foundSupport = false;
    float bestGroundZ = 0.0f;

    auto considerGround = [&](float z) {
        if (!std::isfinite(z) || z > selMin.z() + supportEpsilon)
            return;
        if (!foundSupport || z > bestGroundZ) {
            bestGroundZ = z;
            foundSupport = true;
        }
    };

    for (int i = 0; i < cellReferences.size(); ++i) {
        if (i == mSelectedRefIndex || !cellReferences[i].enabled)
            continue;
        QVector3D otherMin;
        QVector3D otherMax;
        if (!computeRefWorldBounds(i, otherMin, otherMax))
            continue;
        const bool overlapsXY = (otherMax.x() >= selMin.x() && otherMin.x() <= selMax.x()
                              && otherMax.y() >= selMin.y() && otherMin.y() <= selMax.y());
        if (!overlapsXY)
            continue;
        considerGround(otherMax.z());
    }

    const float terrainZ = m_terrain.hasTerrain
        ? terrainHeightAt(ref.position.x(), ref.position.y(), std::numeric_limits<float>::quiet_NaN())
        : std::numeric_limits<float>::quiet_NaN();
    if (std::isfinite(terrainZ))
        considerGround(terrainZ);
    considerGround(mGridHeight);

    const float targetGroundZ = foundSupport
        ? bestGroundZ
        : (std::isfinite(terrainZ) ? terrainZ : mGridHeight);
    const float newZ = targetGroundZ + bottomOffset;
    if (!std::isfinite(newZ))
        return false;

    const float oldZ = ref.position.z();
    const bool changed = std::abs(newZ - oldZ) > 1e-4f;
    if (changed) {
        ref.position.setZ(newZ);
        m_cellRefVBO.dirty = true;
        m_cellRefSolidVBO.dirty = true;
        rebuildPivot();
        updatePivotInfo();
        updateCoordinateReadout();
        if (glWidget)
            glWidget->update();
        emit refTransformCommitted(ref.dataIndex, ref.position,
                                   QVector3D(ref.rotX, ref.rotY, ref.rotZ), ref.scale);
    }

    emit viewportHintMessage(tr("Dropped to ground (Z=%1)").arg(newZ, 0, 'f', 1));
    return true;
}

void NifViewportWidget::setViewportHintOverlayEnabled(bool enabled)
{
    m_viewportHintOverlayEnabled = enabled;
    updateHintOverlay();
}

void NifViewportWidget::updateHintOverlay()
{
    if (!m_hintOverlayLabel)
        return;
    const bool showBadge = m_viewportHintOverlayEnabled
        && !m_firstPersonMode
        && m_viewportMode == ViewportMode::SceneEditor;
    if (!showBadge) {
        if (m_hintOverlayLabel->isVisible())
            m_hintOverlayLabel->setVisible(false);
        return;
    }
    const QString text = tr("WASD/RMB Fly \u2022 G Grid%1 \u2022 A Angle%2 \u2022 F Ground")
        .arg(mSnapToGrid ? tr(" [ON]") : QString(),
             mSnapToAngle ? tr(" [ON]") : QString());
    if (m_hintOverlayLabel->text() != text) {
        m_hintOverlayLabel->setText(text);
        m_hintOverlayLabel->adjustSize();
    }
    if (glWidget) {
        const QPoint glOrigin = glWidget->mapTo(this, QPoint(0, 0));
        const int margin = 10;
        const QPoint targetPos(
            glOrigin.x() + margin,
            glOrigin.y() + qMax(margin, glWidget->height() - m_hintOverlayLabel->height() - margin));
        if (m_hintOverlayLabel->pos() != targetPos)
            m_hintOverlayLabel->move(targetPos);
    }
    const bool wasHidden = !m_hintOverlayLabel->isVisible();
    if (wasHidden)
        m_hintOverlayLabel->setVisible(true);
    if (wasHidden || (m_emptyHintLabel && m_emptyHintLabel->isVisible()))
        m_hintOverlayLabel->raise();
}

void NifViewportWidget::setFirstPersonCameraEnabled(bool enabled)
{
    if (m_firstPersonMode == enabled)
        return;
    m_firstPersonMode = enabled;

    if (enabled) {
        m_savedViewportBarVisible = m_viewportBar ? m_viewportBar->isVisible() : true;
        m_savedCoordLabelVisible = m_coordLabel ? m_coordLabel->isVisible() : true;
        m_savedAnimToolbarVisible = animToolbar ? animToolbar->isVisible() : false;
        m_savedAnimBlendToolbarVisible = animBlendToolbar ? animBlendToolbar->isVisible() : false;
        m_savedParticleToolbarVisible = m_particleToolbar ? m_particleToolbar->isVisible() : false;

        if (m_viewportBar) m_viewportBar->setVisible(false);
        if (m_coordLabel) m_coordLabel->setVisible(false);
        if (m_emptyHintLabel) m_emptyHintLabel->setVisible(false);
        if (m_hintOverlayLabel) m_hintOverlayLabel->setVisible(false);
        if (animToolbar) animToolbar->setVisible(false);
        if (animBlendToolbar) animBlendToolbar->setVisible(false);
        if (m_particleToolbar) m_particleToolbar->setVisible(false);

        mSelectedRefIndex = -1;
        mSelectedRefIndices.clear();
        mHoverRefIndex = -1;
        mGizmoDragging = false;
        mMarqueeSelecting = false;
        dragging = false;
        m_cellRefVBO.dirty = true;
        m_cellRefSolidVBO.dirty = true;
    } else {
        if (m_viewportBar) m_viewportBar->setVisible(m_savedViewportBarVisible);
        if (m_coordLabel) m_coordLabel->setVisible(m_savedCoordLabelVisible);
        if (animToolbar) animToolbar->setVisible(m_savedAnimToolbarVisible);
        if (animBlendToolbar) animBlendToolbar->setVisible(m_savedAnimBlendToolbarVisible);
        if (m_particleToolbar) m_particleToolbar->setVisible(m_savedParticleToolbarVisible);
        updateHintOverlay();
    }

    if (glWidget)
        glWidget->update();
}

void NifViewportWidget::setFirstPersonPose(const QVector3D& eyePos, float yawDeg, float pitchDeg)
{
    m_fpsEyePos = eyePos;
    m_fpsYawDeg = yawDeg;
    m_fpsPitchDeg = qBound(-89.0f, pitchDeg, 89.0f);
    if (glWidget)
        glWidget->update();
}

bool NifViewportWidget::computeRefWorldBounds(int refIndex, QVector3D& minOut, QVector3D& maxOut) const
{
    if (refIndex < 0 || refIndex >= cellReferences.size())
        return false;
    const ViewportCellRef& ref = cellReferences[refIndex];
    const QPair<QVector3D, QVector3D> obb = refObb(ref);
    const QMatrix4x4 rot = refRotationMatrix(ref);
    const QVector3D ax = rot.mapVector(QVector3D(obb.second.x(), 0.0f, 0.0f));
    const QVector3D ay = rot.mapVector(QVector3D(0.0f, obb.second.y(), 0.0f));
    const QVector3D az = rot.mapVector(QVector3D(0.0f, 0.0f, obb.second.z()));
    const QVector3D halfExtents(
        std::abs(ax.x()) + std::abs(ay.x()) + std::abs(az.x()),
        std::abs(ax.y()) + std::abs(ay.y()) + std::abs(az.y()),
        std::abs(ax.z()) + std::abs(ay.z()) + std::abs(az.z()));
    minOut = obb.first - halfExtents;
    maxOut = obb.first + halfExtents;
    return true;
}

bool NifViewportWidget::setCellRefVisible(quint32 formId, bool visible)
{
    if (formId == 0)
        return false;
    bool updated = false;
    for (ViewportCellRef& ref : cellReferences) {
        if (ref.formId == formId) {
            ref.enabled = visible;
            updated = true;
        }
    }
    if (updated) {
        m_cellRefVBO.dirty = true;
        m_cellRefSolidVBO.dirty = true;
        if (glWidget)
            glWidget->update();
    }
    return updated;
}

bool NifViewportWidget::setCellRefTransform(quint32 formId, const QVector3D& pos, const QVector3D& rot)
{
    if (formId == 0)
        return false;
    bool updated = false;
    for (ViewportCellRef& ref : cellReferences) {
        if (ref.formId == formId) {
            ref.position = pos;
            ref.rotX = rot.x();
            ref.rotY = rot.y();
            ref.rotZ = rot.z();
            updated = true;
        }
    }
    if (updated) {
        m_cellRefVBO.dirty = true;
        m_cellRefSolidVBO.dirty = true;
        if (glWidget)
            glWidget->update();
    }
    return updated;
}

void NifViewportWidget::setTracerBeams(const QVector<TracerBeam>& beams)
{
    m_tracerBeams = beams;
    QVector<OverlayVertex> verts;
    verts.reserve(beams.size() * 2);
    for (const TracerBeam& b : beams) {
        verts.append({ b.start, b.color });
        verts.append({ b.end, b.color });
    }
    m_tracerVBO.stage(verts, GL_LINES);
    if (glWidget)
        glWidget->update();
}

void NifViewportWidget::setRuntimeEventFilter(RuntimeEventFilter filter)
{
    m_runtimeEventFilter = std::move(filter);
    m_declinedRuntimeEvent = nullptr;
}
