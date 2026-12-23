#ifndef OPENCK_WORLDAUTHORING_HPP
#define OPENCK_WORLDAUTHORING_HPP

// OpenCK v3.0 M26: testable world-authoring tools — bi-directional door
// linker, terrain-conforming foliage/prop scatter brush, and road/path
// painter with seam stitching and undoable edits. Pure model layer.

#include <QPointF>
#include <QString>
#include <QVector>

class Data;
class UndoStack;

// Identifies one already-placed door reference.
// TES4/TES5: cellFormId + refFormId (or refEditorId).
// TES3: cellFormId + refIndex in Data::tes3CellRefs(cellFormId) (or refEditorId).
struct DoorRef
{
    quint32 cellFormId = 0;
    quint32 refFormId = 0;
    QString refEditorId;
    int refIndex = -1;
};

struct DoorLinkOptions
{
    float arrivalOffset = 96.0f; // game units in front of the target door
    bool bidirectional = true;
};

struct TeleportDestination
{
    float posX = 0.0f;
    float posY = 0.0f;
    float posZ = 0.0f;
    float rotX = 0.0f;
    float rotY = 0.0f;
    float rotZ = 0.0f;
    quint32 targetRefFormId = 0; // TES4/TES5 XTEL target door REFR
    QString targetCellEditorId;  // TES3 DODT/DNAM destination cell
};

struct DoorLinkResult
{
    bool ok = false;
    QString error;
    quint32 doorAFormId = 0; // resolved TES4/TES5 REFR form id (0 for TES3)
    quint32 doorBFormId = 0;
    TeleportDestination aToB;
    TeleportDestination bToA;
};

bool linkDoorsBidirectional(Data& data, const DoorRef& doorA, const DoorRef& doorB,
                            const DoorLinkOptions& options = DoorLinkOptions(),
                            UndoStack* undoStack = nullptr, DoorLinkResult* result = nullptr);

// Base object selector: either a numeric form id or an Editor ID.
struct BaseObjectRef
{
    quint32 formId = 0;
    QString editorId;
};

struct ScatterPropsOptions
{
    int count = 16;
    quint64 seed = 1;
    float radius = 512.0f;      // game units
    float minSpacing = 64.0f;   // game units between scattered roots
    float minScale = 0.85f;
    float maxScale = 1.15f;
};

struct ScatterPropsResult
{
    bool ok = false;
    QString error;
    int placedCount = 0;
    QVector<quint32> refFormIds; // TES4/TES5 created REFR form ids
    QVector<QPointF> positions;  // world X/Y (game units)
    QVector<float> heights;      // bilinear terrain Z (game units)
};

bool scatterProps(Data& data, const QString& worldspaceEditorId, float centerX, float centerY,
                  const QVector<BaseObjectRef>& props, const ScatterPropsOptions& options,
                  UndoStack* undoStack = nullptr, ScatterPropsResult* result = nullptr);

struct RoadPaintResult
{
    bool ok = false;
    QString error;
    int editedCellCount = 0;
    int paintedTileCount = 0; // TES5: VTXT vertex entries; TES3: VTEX tiles
    QVector<quint32> editedLandFormIds;
};

// roadWidth is the flat half-width around the centerline; falloffWidth is the
// smoothstep blend distance beyond it. roadLtex is an LTEX Editor ID, numeric
// form id (TES4/TES5), or numeric LTEX index (TES3); empty skips texturing.
bool paintRoadPath(Data& data, const QString& worldspaceEditorId, const QVector<QPointF>& controlPoints,
                   float roadWidth, float falloffWidth, bool flattenTerrain = true,
                   const QString& roadLtex = QString(), UndoStack* undoStack = nullptr,
                   RoadPaintResult* result = nullptr);

#endif // OPENCK_WORLDAUTHORING_HPP
