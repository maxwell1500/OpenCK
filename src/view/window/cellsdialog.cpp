#include "cellsdialog.hpp"

#include "logger.hpp"

#include "cellmapview.hpp"
#include "model/world/data.hpp"
#include "model/world/collection.hpp"
#include "model/world/record.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/worldspacerecord.hpp"
#include "useinfodialog.hpp"
#include "qtformdialogmanager.hpp"
#include "recordeditsession.hpp"
#include "../../model/world/ckid.hpp"
#include "../../model/tools/formcomponentsresolver.hpp"
#include "../../model/tools/undostack.hpp"
#include "../../model/tools/editrecordcommand.hpp"
#include "../../model/tools/addrecordcommand.hpp"

#include <QComboBox>
#include <QLineEdit>
#include <QTableView>
#include <QSplitter>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QToolBar>
#include <QAction>
#include <QMenu>
#include <QPainter>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPushButton>
#include <QRect>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <vector>
#include <cstring>

namespace
{
constexpr int kCellUnits = 4096;
constexpr int kCellUnitsMW = 8192;   // Morrowind exterior cells span 8192 units
constexpr int kCellUnitsSF = 100;    // Starfield exterior cells span 100 meters

// Morrowind CELL header DATA: 12-byte payload (flags + gridX + gridY); a
// negative axis marks an interior. Mirrors test_tes3cellrefs's measured layout.
static bool tes3GridOf(const Tes3Record& rec, qint32& gx, qint32& gy)
{
    for (const RawSubRecord& raw : rec.rawSubRecords) {
        if (raw.name != NAME('DATA') || raw.data.size() < 12)
            continue;
        memcpy(&gx, raw.data.constData() + 4, 4);
        memcpy(&gy, raw.data.constData() + 8, 4);
        return true;
    }
    gx = gy = 0;
    return false;
}
}

class CellMapCanvas : public QWidget
{
    Q_OBJECT

public:
    explicit CellMapCanvas(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setMinimumSize(200, 200);
        setMouseTracking(true);
        mView.setWidgetSize(size());
    }

    void setReferences(const QVector<QPointF>& pts)
    {
        mPoints = pts;
        clearSelection();
        if (mCellX < 0 && mCellY < 0 && !mPoints.isEmpty())
            setCellGrid(mCellX, mCellY);
        else
            update();
    }
    int mUnit = kCellUnits;   // on-disk cell edge; Morrowind rows push 8192
    void setCellUnit(int units) { mUnit = units; update(); }

    void setCellGrid(qint32 x, qint32 y)
    {
        mCellX = x;
        mCellY = y;
        mView.setWidgetSize(size());
        if (x < 0 && y < 0 && !mPoints.isEmpty() && width() > 10 && height() > 10)
        {
            double minX = mPoints[0].x(), maxX = mPoints[0].x();
            double minY = mPoints[0].y(), maxY = mPoints[0].y();
            for (const auto& pt : mPoints) {
                minX = qMin(minX, pt.x());
                maxX = qMax(maxX, pt.x());
                minY = qMin(minY, pt.y());
                maxY = qMax(maxY, pt.y());
            }
            double span = qMax(512.0, qMax(maxX - minX, maxY - minY) * 1.3);
            double px = qMin(width() * 0.85 / span, height() * 0.85 / span);
            mView.setCenterWorld(QPointF((minX + maxX) * 0.5, (minY + maxY) * 0.5));
            mView.setPxPerUnit(px);
        }
        else
        {
            mView.fitCell(x, y, size(), static_cast<double>(mUnit));
        }
        update();
    }
    QVector<int> selectedRows() const { return mSelectedRows; }

    void setSelectedRows(const QVector<int>& rows)
    {
        QSet<int> unique;
        for (int r : rows)
            unique.insert(r);
        mSelectedRows = unique.values();
        std::sort(mSelectedRows.begin(), mSelectedRows.end());
        update();
    }

    void clearSelection()
    {
        mSelectedRows.clear();
        update();
    }

signals:
    void markerClicked(int row);
    void selectionChanged(const QVector<int>& rows);
    void hoverChanged(int row);
    void cursorWorldPos(const QPointF& worldPos);
    void viewChanged();

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor(24, 26, 32)); // Dark theme slate, never solid black

        const bool isInterior = (mCellX < 0 && mCellY < 0);
        const double px = mView.pxPerUnit();

        if (!isInterior)
        {
            const QPointF tl = mView.worldToScreen(QPointF(mCellX * mUnit, mCellY * mUnit));
            const QRectF cellRect(tl.x(), tl.y(), mUnit * px, mUnit * px);
            if (cellRect.intersects(QRectF(rect())))
            {
                p.fillRect(cellRect, QColor(36, 44, 58, 140));
                p.setPen(QPen(QColor(80, 140, 220), 1.5));
                p.drawRect(cellRect);

                const int step = qMax(10, mUnit / 8);
                if (step * px <= 32768) {
                    p.setPen(QPen(QColor(48, 56, 70), 1));
                    for (int u = step; u < mUnit; u += step)
                    {
                        const double s = u * px;
                        if (s < 6) continue;
                        p.drawLine(QPointF(tl.x() + s, tl.y()),
                                   QPointF(tl.x() + s, tl.y() + mUnit * px));
                        p.drawLine(QPointF(tl.x(), tl.y() + s),
                                   QPointF(tl.x() + mUnit * px, tl.y() + s));
                    }
                }
            }
        }
        else if (!mPoints.isEmpty())
        {
            // Draw interior bounding frame
            double minX = mPoints[0].x(), maxX = mPoints[0].x();
            double minY = mPoints[0].y(), maxY = mPoints[0].y();
            for (const auto& pt : mPoints) {
                minX = qMin(minX, pt.x());
                maxX = qMax(maxX, pt.x());
                minY = qMin(minY, pt.y());
                maxY = qMax(maxY, pt.y());
            }
            const QPointF tl = mView.worldToScreen(QPointF(minX - 64.0, minY - 64.0));
            const QRectF intRect(tl.x(), tl.y(), (maxX - minX + 128.0) * px, (maxY - minY + 128.0) * px);
            p.fillRect(intRect, QColor(38, 42, 52, 120));
            p.setPen(QPen(QColor(120, 140, 170, 180), 1, Qt::DashLine));
            p.drawRect(intRect);
        }

        for (int i = 0; i < mPoints.size(); ++i)
        {
            const QPointF sp = mView.worldToScreen(mPoints[i]);
            if (mSelectedRows.contains(i))
            {
                p.setPen(QPen(Qt::white, 1));
                p.setBrush(QColor(255, 220, 40));
                p.drawEllipse(sp, 4.0, 4.0);
            }
            else
            {
                p.setPen(QPen(QColor(30, 80, 50), 0.5));
                p.setBrush(QColor(70, 200, 120));
                p.drawRect(QRectF(sp.x() - 2.5, sp.y() - 2.5, 5.0, 5.0));
            }
            if (i == mHoverRow)
            {
                p.setPen(QPen(Qt::white, 1.5));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(sp, 5.5, 5.5);
            }
        }

        if (mMarqueeActive)
        {
            p.fillRect(mMarqueeRect, QColor(60, 120, 255, 60));
            p.setPen(QPen(QColor(120, 170, 255), 1));
            p.drawRect(mMarqueeRect);
        }

        // Header banner pill
        p.fillRect(QRect(0, 0, width(), 22), QColor(16, 18, 24, 220));
        p.setPen(QPen(QColor(220, 225, 235), 1));
        if (isInterior)
            p.drawText(8, 15, QStringLiteral("Interior Cell | %1 References").arg(mPoints.size()));
        else
            p.drawText(8, 15, QStringLiteral("Cell (%1, %2) | %3 References").arg(mCellX).arg(mCellY).arg(mPoints.size()));
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
        {
            const int hit = mView.hitTest(mPoints, event->pos());
            if (hit >= 0)
            {
                if (event->modifiers() & Qt::ShiftModifier)
                {
                    if (mSelectedRows.contains(hit))
                        mSelectedRows.removeAll(hit);
                    else
                        mSelectedRows.push_back(hit);
                    std::sort(mSelectedRows.begin(), mSelectedRows.end());
                }
                else if (event->modifiers() & Qt::ControlModifier)
                {
                    if (!mSelectedRows.contains(hit))
                        mSelectedRows.push_back(hit);
                    std::sort(mSelectedRows.begin(), mSelectedRows.end());
                }
                else
                {
                    mSelectedRows = { hit };
                }
                update();
                emit markerClicked(hit);
                emit selectionChanged(selectedRows());
            }
            else
            {
                mMarqueeActive = true;
                mMarqueeOrigin = event->pos();
                mMarqueeRect = QRect(mMarqueeOrigin, QSize());
                update();
            }
        }
        else if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton)
        {
            mPanning = true;
            mLastPanPos = event->pos();
            setCursor(Qt::ClosedHandCursor);
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (mPanning)
        {
            mView.panByPixels(QPointF(event->pos() - mLastPanPos));
            mLastPanPos = event->pos();
            update();
            emit viewChanged();
        }
        else if (mMarqueeActive)
        {
            mMarqueeRect = QRect(mMarqueeOrigin, event->pos()).normalized();
            mSelectedRows.clear();
            for (int i = 0; i < mPoints.size(); ++i)
            {
                if (mMarqueeRect.contains(mView.worldToScreen(mPoints[i]).toPoint()))
                    mSelectedRows.push_back(i);
            }
            update();
            emit selectionChanged(selectedRows());
        }
        else
        {
            const int hit = mView.hitTest(mPoints, event->pos());
            if (hit != mHoverRow)
            {
                mHoverRow = hit;
                update();
                emit hoverChanged(hit);
            }
            emit cursorWorldPos(mView.worldAt(event->pos()));
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        mPanning = false;
        unsetCursor();
        mMarqueeActive = false;
        update();
        QWidget::mouseReleaseEvent(event);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        const double factor = event->angleDelta().y() > 0 ? 1.25 : 0.8;
        mView.zoomAt(event->position(), factor);
        update();
        emit viewChanged();
        QWidget::wheelEvent(event);
    }

    void resizeEvent(QResizeEvent* event) override
    {
        setCellGrid(mCellX, mCellY);
        QWidget::resizeEvent(event);
    }
private:
    CellMapView mView;
    QVector<QPointF> mPoints;
    QVector<int> mSelectedRows;
    int mHoverRow = -1;
    bool mPanning = false;
    QPoint mLastPanPos;
    bool mMarqueeActive = false;
    QPoint mMarqueeOrigin;
    QRect mMarqueeRect;
    qint32 mCellX = 0;
    qint32 mCellY = 0;
};

// ============================================================================
// CellTableModel Implementation
// ============================================================================

CellTableModel::CellTableModel(Data* data, QObject* parent)
    : QAbstractTableModel(parent), mData(data)
{
}

int CellTableModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(mRows.size());
}

int CellTableModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

QVariant CellTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
        return {};
    switch (section)
    {
    case 0: return QStringLiteral("Editor ID");
    case 1: return QStringLiteral("Form ID");
    case 2: return QStringLiteral("Grid (X, Y)");
    case 3: return QStringLiteral("Name");
    case 4: return QStringLiteral("Location");
    case 5: return QStringLiteral("Has Water");
    }
    return {};
}

QVariant CellTableModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || role != Qt::DisplayRole)
        return {};
    if (index.row() < 0 || index.row() >= static_cast<int>(mRows.size()))
        return {};
    const CellTableModel::Row& row = mRows[index.row()];
    if (row.t3) {
        switch (index.column())
        {
        case 0: return row.t3->editorId;
        case 1: return QStringLiteral("0x%1").arg(row.tes3FormId, 8, 16, QChar('0'));
        case 2:
            if (row.interior)
                return QStringLiteral("Interior");
            return QString("%1, %2").arg(row.gridX).arg(row.gridY);
        case 3: return row.t3->editorId;   // MW CELL names live in the NAME subrecord
        case 4: return {};                 // no owner cells in TES3
        case 5: return QStringLiteral("No");   // water is a worldspace feature
        }
        return {};
    }
    const auto& rec = row.tes4();
    switch (index.column())
    {
    case 0: return rec.editorId;
    case 1: return QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
    case 2:
        if (rec.flags & 1)
            return QStringLiteral("Interior");
        return QString("%1, %2").arg(static_cast<qint32>(rec.cellX)).arg(static_cast<qint32>(rec.cellY));
    case 3: return rec.cellName;
    case 4:
        if (rec.owner != 0)
            return QString("0x%1").arg(rec.owner, 8, 16, QChar('0'));
        return {};
    case 5:
        return rec.hasWaterHeight ? QString("Yes (%1)").arg(rec.waterHeight, 0, 'f', 1)
                                  : QStringLiteral("No");
    }
    return {};
}

int CellTableModel::rowForIndex(int collectionRow) const
{
    for (int i = 0; i < static_cast<int>(mRows.size()); ++i)
        if (mRows[i].collectionRow == collectionRow)
            return i;
    return -1;
}

const CellRecord* CellTableModel::recordAt(int row) const
{
    if (row < 0 || row >= static_cast<int>(mRows.size()))
        return nullptr;
    return mRows[row].rec;   // null for TES3 rows; use rowFormId()/rowGrid() instead
}

int CellTableModel::collectionRowAt(int row) const
{
    if (row < 0 || row >= static_cast<int>(mRows.size()))
        return -1;
    return mRows[row].collectionRow;
}
quint32 CellTableModel::rowFormId(int row) const
{
    if (row < 0 || row >= static_cast<int>(mRows.size()))
        return 0;
    if (mRows[row].t3)
        return mRows[row].tes3FormId;   // synthetic collection key, not record.formId
    return mRows[row].tes4().formId;
}

void CellTableModel::rowGrid(int row, qint32& x, qint32& y) const
{
    if (row < 0 || row >= static_cast<int>(mRows.size())) {
        x = y = 0;
        return;
    }
    if (mRows[row].t3) {
        x = mRows[row].gridX;
        y = mRows[row].gridY;
        return;
    }
    x = mRows[row].tes4().cellX;
    y = mRows[row].tes4().cellY;
}


void CellTableModel::setWorldspace(const WorldspaceRecord* ws, bool interiorsOnly, bool exteriorsOnly)
{
    beginResetModel();
    mAllRows.clear();
    mInteriorsOnly = interiorsOnly;
    mExteriorsOnly = exteriorsOnly;
    mCurrentWs = ws;
    if (!mData) { endResetModel(); return; }
    // Morrowind: every TES3 CELL record is a row (no worldspaces exist).
    if (mData->currentGame() == GameFormat::Game::Morrowind) {
        const auto typed = mData->allCollectionsWithTypes();
        for (const auto& tc : typed) {
            auto* cells3 = dynamic_cast<IdCollection<Tes3Record>*>(tc.collection);
            if (!cells3 || tc.type != CkId::Type_Cel_)
                continue;
            for (int i = 0; i < cells3->size(); ++i) {
                const Tes3Record& rec = cells3->getRecord(i).get();
                if (rec.code != NAME('CELL'))
                    continue;
                qint32 gx = 0, gy = 0;
                const bool hasGrid = tes3GridOf(rec, gx, gy);
                const bool interior = !hasGrid || (gx < 0 && gy < 0);
                if (interiorsOnly && !interior)   // "Interiors" mode hides exteriors
                    continue;
                if (exteriorsOnly && interior)    // "Morrowind" worldspace mode hides interiors
                    continue;
                Row r;
                r.t3 = &rec;
                r.collectionRow = i;
                r.tes3FormId = cells3->getFormId(i);
                r.gridX = interior ? -1 : gx;
                r.gridY = interior ? -1 : gy;
                r.interior = interior;
                mAllRows.push_back(r);
            }
        }
        applyFilter();
        endResetModel();
        return;
    }

    mData->ensureTypeLoaded(static_cast<int>(CkId::Type_Cel_));
    const auto& cells = mData->getCellCollection();
    const int n = cells.size();
    if (interiorsOnly)
    {
        for (int i = 0; i < n; ++i)
        {
            const auto& rec = cells.getRecord(i);
            if (rec.isDeleted()) continue;
            if ((rec.get().flags & 1) != 0)
                mAllRows.push_back(Row{ &rec.get(), nullptr, i });
        }
    }
    else if (!ws)
    {
        for (int i = 0; i < n; ++i)
        {
            const auto& rec = cells.getRecord(i);
            if (rec.isDeleted()) continue;
            mAllRows.push_back(Row{ &rec.get(), nullptr, i });
        }
    }
    else
    {
        const QVector<quint32> cellIds =
            mData ? mData->cellsInWorldspace(ws->formId) : QVector<quint32>();
        const QSet<quint32> cellSet(cellIds.begin(), cellIds.end());
        for (int i = 0; i < n; ++i)
        {
            const auto& rec = cells.getRecord(i);
            if (rec.isDeleted()) continue;
            if (cellSet.contains(rec.get().formId))
                mAllRows.push_back(Row{ &rec.get(), nullptr, i });
        }
    }
    applyFilter();
    endResetModel();
}

void CellTableModel::setFilter(const QString& filter)
{
    beginResetModel();
    mFilterText = filter.trimmed();
    applyFilter();
    endResetModel();
}

void CellTableModel::applyFilter()
{
    mRows.clear();
    for (const auto& r : mAllRows)
    {
        if (mFilterText.isEmpty())
        {
            mRows.push_back(r);
            continue;
        }
        const quint32 fid = r.t3 ? r.t3->formId : r.tes4().formId;
        const QString edid = r.t3 ? r.t3->editorId : r.tes4().editorId;
        // MW CELL records carry the cell name in NAME, so editorId doubles as both.
        const QString name = r.t3 ? r.t3->editorId : r.tes4().cellName;
        const QString formIdStr = QStringLiteral("0x%1").arg(fid, 8, 16, QChar('0'));
        if (edid.contains(mFilterText, Qt::CaseInsensitive)
            || name.contains(mFilterText, Qt::CaseInsensitive)
            || formIdStr.contains(mFilterText, Qt::CaseInsensitive))
        {
            mRows.push_back(r);
        }
    }
}

// ============================================================================
// RefrTableModel Implementation
// ============================================================================

RefrTableModel::RefrTableModel(Data* data, QObject* parent)
    : QAbstractTableModel(parent), mData(data)
{
}

int RefrTableModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) return 0;
    return mTes3Mode ? static_cast<int>(mTes3.size()) : static_cast<int>(mRows.size());
}

int RefrTableModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 9;
}

QVariant RefrTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
        return {};
    switch (section)
    {
    case 0: return QStringLiteral("Form ID");
    case 1: return QStringLiteral("Editor ID");
    case 2: return QStringLiteral("Base Object");
    case 3: return QStringLiteral("Type");
    case 4: return QStringLiteral("Position (X, Y, Z)");
    case 5: return QStringLiteral("Rotation (X, Y, Z)");
    case 6: return QStringLiteral("Scale");
    case 7: return QStringLiteral("Persistent");
    case 8: return QStringLiteral("Disabled");
    }
    return {};
}

QVariant RefrTableModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || role != Qt::DisplayRole)
        return {};
    if (mTes3Mode) {
        // MW rows are embedded FRMR groups: value copies, no stored record.
        if (index.row() < 0 || index.row() >= static_cast<int>(mTes3.size()))
            return {};
        const Tes3CellRef& t = mTes3[index.row()];
        switch (index.column())
        {
        case 0: return QStringLiteral("-");   // TES3 has no form ids
        case 1: return QString();             // placed refs have no editor id
        case 2: return t.baseEditorId;
        case 3: return QStringLiteral("Reference");
        case 4: return QString("%1, %2, %3").arg(t.posX, 0, 'f', 1).arg(t.posY, 0, 'f', 1).arg(t.posZ, 0, 'f', 1);
        case 5: {
            const double deg = 180.0 / 3.14159265358979;   // on-disk radians -> degrees display
            return QString("%1, %2, %3")
                       .arg(t.rotX * deg, 0, 'f', 1).arg(t.rotY * deg, 0, 'f', 1).arg(t.rotZ * deg, 0, 'f', 1);
        }
        case 6: return QString::number(t.scale, 'f', 2);
        case 7: return QStringLiteral("No");
        case 8: return QStringLiteral("No");
        }
        return {};
    }
    if (index.row() < 0 || index.row() >= static_cast<int>(mRows.size()) || !mData)
        return {};
    const auto& refrs = mData->getRefrCollection();
    const int idx = mRows[index.row()];
    if (idx < 0 || idx >= refrs.size())
        return {};
    const auto* r = &refrs.getRecord(idx).get();
    switch (index.column())
    {
    case 0: return QStringLiteral("0x%1").arg(r->formId, 8, 16, QChar('0'));
    case 1: return r->editorId;
    case 2:
    {
        QString typeName;
        return resolveBaseName(r->baseId, &typeName);
    }
    case 3:
    {
        QString typeName;
        resolveBaseName(r->baseId, &typeName);
        return typeName.isEmpty() ? QStringLiteral("Reference") : typeName;
    }
    case 4: return QString("%1, %2, %3").arg(r->posX, 0, 'f', 1).arg(r->posY, 0, 'f', 1).arg(r->posZ, 0, 'f', 1);
    case 5: return QString("%1, %2, %3").arg(r->rotX, 0, 'f', 1).arg(r->rotY, 0, 'f', 1).arg(r->rotZ, 0, 'f', 1);
    case 6: return QString::number(r->scale, 'f', 2);
    case 7: return (r->hasEdid || r->lockLevel != 0) ? QStringLiteral("Yes") : QStringLiteral("No");
    case 8: return r->initiallyDisabled ? QStringLiteral("Yes") : QStringLiteral("No");
    }
    return {};
}

const RefrRecord* RefrTableModel::recordAt(int row) const
{
    if (!mData || mTes3Mode || row < 0 || row >= static_cast<int>(mRows.size()))
        return nullptr;
    const auto& refrs = mData->getRefrCollection();
    const int idx = mRows[row];
    if (idx < 0 || idx >= refrs.size())
        return nullptr;
    return &refrs.getRecord(idx).get();
}
quint32 RefrTableModel::rowFormId(int row) const
{
    // MW placed references carry no form id of their own.
    const RefrRecord* r = recordAt(row);
    return r ? r->formId : 0;
}


int RefrTableModel::count() const
{
    return mTes3Mode ? static_cast<int>(mTes3.size()) : static_cast<int>(mRows.size());
}


void RefrTableModel::setCell(const CellRecord* cell)
{
    beginResetModel();
    mTes3Mode = false;
    mAllTes3.clear();
    mAllRows.clear();
    mAllPoints.clear();
    if (!mData || !cell) { endResetModel(); return; }

    mData->ensureCellRefsLoaded(cell->formId);

    const auto& refrs = mData->getRefrCollection();
    const int n = refrs.size();
    const bool isInterior = (cell->flags & 1) != 0;
    const qint32 cx = static_cast<qint32>(cell->cellX);
    const qint32 cy = static_cast<qint32>(cell->cellY);
    const quint32 cellFid = cell->formId;

    const int cellUnits = (mData->currentGame() == GameFormat::Game::Starfield) ? kCellUnitsSF : kCellUnits;
    for (int i = 0; i < n; ++i)
    {
        const auto& rec = refrs.getRecord(i);
        if (rec.isDeleted()) continue;
        const auto& r = rec.get();

        bool match = false;
        const quint32 pCell = mData->parentCellOfRefr(r.formId);
        if (pCell != 0 && pCell == cellFid)
        {
            match = true;
        }
        else if (!isInterior)
        {
            const qint32 gx = static_cast<qint32>(std::floor(r.posX / cellUnits));
            const qint32 gy = static_cast<qint32>(std::floor(r.posY / cellUnits));
            if (gx == cx && gy == cy)
                match = true;
        }

        if (!match) continue;
        mAllRows.push_back(i);
        mAllPoints.push_back(QPointF(r.posX, r.posY));
    }
    applyFilter();
    endResetModel();
}
void RefrTableModel::setTes3Cell(quint32 cellFormId)
{
    beginResetModel();
    mAllTes3 = mData ? mData->tes3CellRefs(cellFormId) : QVector<Tes3CellRef>();
    mTes3Mode = true;
    applyFilter();
    endResetModel();
}

void RefrTableModel::setFilter(const QString& filter)
{
    beginResetModel();
    mFilterText = filter.trimmed();
    applyFilter();
    endResetModel();
}

QString RefrTableModel::resolveBaseName(quint32 baseId, QString* outType) const
{
    if (baseId == 0 || !mData)
        return QStringLiteral("None");
    if (mBaseCache.contains(baseId))
    {
        const auto& pair = mBaseCache.value(baseId);
        if (outType) *outType = pair.second;
        return pair.first;
    }

    QString resolvedName;
    QString typeName = QStringLiteral("Reference");
    const auto typedCols = mData->allCollectionsWithTypes();
    for (const auto& tc : typedCols)
    {
        if (tc.collection && tc.collection->containsFormId(baseId))
        {
            typeName = CkId(tc.type).getTypeName();
            if (auto* baseColl = dynamic_cast<BaseCollection*>(tc.collection))
            {
                for (int i = 0; i < baseColl->size(); ++i)
                {
                    if (baseColl->getFormId(i) == baseId)
                    {
                        resolvedName = baseColl->getId(i);
                        break;
                    }
                }
            }
            break;
        }
    }

    if (resolvedName.isEmpty())
        resolvedName = mData->editorIdForFormId(baseId);

    if (resolvedName.isEmpty())
        resolvedName = QString("0x%1").arg(baseId, 8, 16, QChar('0'));
    else
        resolvedName = QString("%1 (0x%2)").arg(resolvedName).arg(baseId, 8, 16, QChar('0'));

    mBaseCache.insert(baseId, qMakePair(resolvedName, typeName));
    if (outType) *outType = typeName;
    return resolvedName;
}

void RefrTableModel::applyFilter()
{
    mRows.clear();
    mPoints.clear();
    if (mTes3Mode) {
        // MW rows stay read-only: they live inside the CELL record, so table
        // edits would have nowhere to write back.
        for (const Tes3CellRef& t : mAllTes3) {
            if (!mFilterText.isEmpty()
                && !t.baseEditorId.contains(mFilterText, Qt::CaseInsensitive))
                continue;
            mTes3.push_back(t);
            mPoints.push_back(QPointF(t.posX, t.posY));
        }
        return;
    }
    mTes3.clear();
    if (!mData) return;
    const auto& refrs = mData->getRefrCollection();
    for (int i = 0; i < static_cast<int>(mAllRows.size()); ++i)
    {
        const int colIdx = mAllRows[i];
        if (colIdx < 0 || colIdx >= refrs.size()) continue;
        const auto* r = &refrs.getRecord(colIdx).get();
        const QString formId = QStringLiteral("0x%1").arg(r->formId, 8, 16, QChar('0'));
        if (mFilterText.isEmpty()
            || r->editorId.contains(mFilterText, Qt::CaseInsensitive)
            || formId.contains(mFilterText, Qt::CaseInsensitive)
            || resolveBaseName(r->baseId, nullptr).contains(mFilterText, Qt::CaseInsensitive))
        {
            mRows.push_back(colIdx);
            mPoints.push_back(mAllPoints[i]);
        }
    }
}

// ============================================================================
// CellViewPanel Implementation
// ============================================================================

CellViewPanel::CellViewPanel(Data* data, QWidget* parent)
    : QWidget(parent), mData(data), mRefrContextMenu(nullptr)
{
    LOG_INFO(QStringLiteral("CellViewPanel created"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(2, 2, 2, 2);
    root->setSpacing(2);

    auto* topBar = new QHBoxLayout();
    topBar->setContentsMargins(0, 0, 0, 0);
    topBar->addWidget(new QLabel(QStringLiteral("Worldspace:"), this));
    mWorldspaceCombo = new QComboBox(this);
    refreshWorldspaces();
    topBar->addWidget(mWorldspaceCombo, 1);

    auto* mapToggleBtn = new QPushButton(QStringLiteral("2D Map"), this);
    mapToggleBtn->setCheckable(true);
    mapToggleBtn->setChecked(false);
    mapToggleBtn->setToolTip(QStringLiteral("Toggle optional 2D top-down cell reference map"));
    topBar->addWidget(mapToggleBtn);
    root->addLayout(topBar);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    auto* leftPane = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(2);

    mCellFilterEdit = new QLineEdit(leftPane);
    mCellFilterEdit->setPlaceholderText(QStringLiteral("Filter cells by Name/ID..."));
    mCellFilterEdit->setClearButtonEnabled(true);
    leftLayout->addWidget(mCellFilterEdit);

    mCellTable = new QTableView(leftPane);
    mCellModel = new CellTableModel(mData, this);
    mCellTable->setModel(mCellModel);
    mCellTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mCellTable->setSelectionMode(QAbstractItemView::SingleSelection);
    mCellTable->setAlternatingRowColors(true);
    mCellTable->verticalHeader()->setVisible(false);
    mCellTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    mCellTable->horizontalHeader()->setStretchLastSection(true);
    mCellTable->setColumnWidth(0, 170);
    mCellTable->setColumnWidth(1, 86);
    mCellTable->setColumnWidth(2, 80);
    mCellTable->setToolTip(QStringLiteral("Click a cell to list its objects; double-click to load in Render Window"));
    leftLayout->addWidget(mCellTable, 1);
    splitter->addWidget(leftPane);

    auto* rightSplit = new QSplitter(Qt::Vertical, splitter);
    rightSplit->setChildrenCollapsible(false);

    mMapCanvas = new CellMapCanvas(rightSplit);
    mMapCanvas->setVisible(false); // Hidden by default for OG Creation Kit cell+object table workflow
    rightSplit->addWidget(mMapCanvas);

    connect(mapToggleBtn, &QPushButton::toggled, mMapCanvas, &QWidget::setVisible);

    auto* rightBottom = new QWidget(rightSplit);
    auto* rbLayout = new QVBoxLayout(rightBottom);
    rbLayout->setContentsMargins(0, 0, 0, 0);
    rbLayout->setSpacing(2);

    mFilterEdit = new QLineEdit(rightBottom);
    mFilterEdit->setPlaceholderText(QStringLiteral("Filter objects in cell by ID/Base..."));
    mFilterEdit->setClearButtonEnabled(true);
    rbLayout->addWidget(mFilterEdit);

    mRefrTable = new QTableView(rightBottom);
    mRefrModel = new RefrTableModel(mData, this);
    mRefrTable->setModel(mRefrModel);
    mRefrTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    mRefrTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    mRefrTable->setAlternatingRowColors(true);
    mRefrTable->setContextMenuPolicy(Qt::CustomContextMenu);
    mRefrTable->verticalHeader()->setVisible(false);
    mRefrTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    mRefrTable->horizontalHeader()->setStretchLastSection(true);
    mRefrTable->setColumnWidth(0, 86);
    mRefrTable->setColumnWidth(1, 140);
    mRefrTable->setColumnWidth(2, 180);
    rbLayout->addWidget(mRefrTable, 1);
    rightSplit->addWidget(rightBottom);

    splitter->addWidget(rightSplit);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    root->addWidget(splitter, 1);

    setMinimumSize(320, 260);

    mCellModel->setWorldspace(nullptr, true); // default to Interiors
    if (mData && mData->currentGame() == GameFormat::Game::Morrowind)
        mMapCanvas->setCellUnit(kCellUnitsMW);
    else if (mData && (mData->currentGame() == GameFormat::Game::Starfield))
        mMapCanvas->setCellUnit(kCellUnitsSF);
    else
        mMapCanvas->setCellUnit(kCellUnits);   // 8192-unit exterior cells
    connect(mWorldspaceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
        this, &CellViewPanel::onWorldspaceChanged);
    connect(mCellTable->selectionModel(), &QItemSelectionModel::currentChanged,
        this, &CellViewPanel::onCellSelected);
    connect(mCellTable, &QTableView::doubleClicked,
        this, &CellViewPanel::onCellDoubleClicked);
    connect(mRefrTable->selectionModel(), &QItemSelectionModel::currentChanged,
        this, &CellViewPanel::onRefrTableSelectionChanged);
    connect(mRefrTable, &QTableView::doubleClicked,
        this, &CellViewPanel::onRefrTableDoubleClicked);
    connect(mRefrTable, &QTableView::customContextMenuRequested,
        this, &CellViewPanel::onRefrContextMenu);

    connect(mCellFilterEdit, &QLineEdit::textChanged, this, [this](const QString& text)
    {
        if (mCellModel)
            mCellModel->setFilter(text);
    });
    connect(mFilterEdit, &QLineEdit::textChanged, this, [this](const QString& text)
    {
        if (mRefrModel)
            mRefrModel->setFilter(text);
    });

    connect(mMapCanvas, &CellMapCanvas::markerClicked, this, [this](int row)
    {
        syncTableToCanvas(row);
    });
    connect(mMapCanvas, &CellMapCanvas::selectionChanged, this, [this](const QVector<int>& rows)
    {
        if (!rows.isEmpty()) syncTableToCanvas(rows.first());
    });
    connect(mMapCanvas, &CellMapCanvas::cursorWorldPos, this, &CellViewPanel::cursorWorldPos);
    connect(mMapCanvas, &CellMapCanvas::viewChanged, this, &CellViewPanel::viewChanged);
}

const CellRecord* CellViewPanel::currentCell() const
{
    if (!mCellTable || !mCellModel) return nullptr;
    const QModelIndex idx = mCellTable->currentIndex();
    if (!idx.isValid()) return nullptr;
    return mCellModel->recordAt(idx.row());
}

const RefrRecord* CellViewPanel::currentRef() const
{
    if (!mRefrTable || !mRefrModel) return nullptr;
    const QModelIndex idx = mRefrTable->currentIndex();
    if (!idx.isValid()) return nullptr;
    return mRefrModel->recordAt(idx.row());
}

void CellViewPanel::selectCellByFormId(quint32 cellFormId)
{
    if (!mCellModel || !mCellTable) return;
    for (int r = 0; r < mCellModel->rowCount(); ++r)
    {
        if (mCellModel->rowFormId(r) == cellFormId)
        {
            QModelIndex idx = mCellModel->index(r, 0);
            mCellTable->setCurrentIndex(idx);
            mCellTable->scrollTo(idx);
            return;
        }
    }
}

void CellViewPanel::selectRefByFormId(quint32 refrFormId)
{
    if (!mRefrModel || !mRefrTable) return;
    for (int r = 0; r < mRefrModel->count(); ++r)
    {
        const auto* ref = mRefrModel->recordAt(r);
        if (ref && ref->formId == refrFormId)
        {
            QModelIndex idx = mRefrModel->index(r, 0);
            mRefrTable->setCurrentIndex(idx);
            mRefrTable->scrollTo(idx);
            return;
        }
    }
}
bool CellViewPanel::setCurrentWorldspace(const QString& editorId)
{
    if (!mWorldspaceCombo) return false;
    for (int i = 0; i < mWorldspaceCombo->count(); ++i)
    {
        if (mWorldspaceCombo->itemData(i).toString().compare(editorId, Qt::CaseInsensitive) == 0
            || mWorldspaceCombo->itemText(i).compare(editorId, Qt::CaseInsensitive) == 0)
        {
            mWorldspaceCombo->setCurrentIndex(i);
            return true;
        }
    }
    return false;
}


void CellViewPanel::refreshWorldspaces()
{
    if (!mWorldspaceCombo) return;
    const QString currentSelected = mWorldspaceCombo->currentData().toString();
    mWorldspaceCombo->blockSignals(true);
    mWorldspaceCombo->clear();
    mWorldspaceCombo->addItem(QStringLiteral("Interiors"), QStringLiteral("__INTERIORS__"));
    if (mData)
    {
        if (mData->currentGame() == GameFormat::Game::Morrowind)
        {
            mWorldspaceCombo->addItem(QStringLiteral("Morrowind"), QStringLiteral("Morrowind"));
        }
        else
        {
            mData->ensureTypeLoaded(static_cast<int>(CkId::Type_WRLD_));
            const auto& ws = mData->getWorldspaceCollection();
            const int n = ws.size();
            for (int i = 0; i < n; ++i)
            {
                const auto& rec = ws.getRecord(i);
                if (rec.isDeleted()) continue;
                const auto& w = rec.get();
                QString label = w.editorId.isEmpty() ? w.name : w.editorId;
                mWorldspaceCombo->addItem(label, w.editorId);
            }
        }
    }
    mWorldspaceCombo->addItem(QStringLiteral("(All cells)"), QStringLiteral("__ALL__"));
    mWorldspaceCombo->blockSignals(false);

    if (!currentSelected.isEmpty())
        setCurrentWorldspace(currentSelected);
    else
        mWorldspaceCombo->setCurrentIndex(0);
}

void CellViewPanel::setData(Data* data)
{
    mData = data;
    if (mCellModel)
        mCellModel->setData(data);
    if (mRefrModel)
        mRefrModel->setData(data);
    if (mData && mData->currentGame() == GameFormat::Game::Morrowind)
        mMapCanvas->setCellUnit(kCellUnitsMW);
    else if (mData && (mData->currentGame() == GameFormat::Game::Starfield))
        mMapCanvas->setCellUnit(kCellUnitsSF);
    else
        mMapCanvas->setCellUnit(kCellUnits);
    refreshWorldspaces();
    onWorldspaceChanged(mWorldspaceCombo->currentIndex());
}

void CellViewPanel::onWorldspaceChanged(int index)
{
    if (!mData || index < 0) return;
    const QString data = mWorldspaceCombo->itemData(index).toString();

    if (data == QStringLiteral("__INTERIORS__"))
    {
        mCellModel->setWorldspace(nullptr, true, false);
    }
    else if (data == QStringLiteral("__ALL__"))
    {
        mCellModel->setWorldspace(nullptr, false, false);
    }
    else if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        mCellModel->setWorldspace(nullptr, false, true);
    }
    else
    {
        const auto& wsc = mData->getWorldspaceCollection();
        int row = wsc.searchId(data);
        const WorldspaceRecord* ws = (row >= 0) ? &wsc.getRecord(row).get() : nullptr;
        mCellModel->setWorldspace(ws, false, false);
    }
    if (mCellModel && mCellModel->rowCount() > 0)
    {
        QModelIndex firstIdx = mCellModel->index(0, 0);
        mCellTable->setCurrentIndex(firstIdx);
        onCellSelected(firstIdx);
    }
}

void CellViewPanel::syncTableToCanvas(int canvasRow)
{
    if (!mRefrModel) return;
    if (canvasRow < 0 || canvasRow >= mRefrModel->count()) return;
    QModelIndex idx = mRefrModel->index(canvasRow, 0);
    mRefrTable->setCurrentIndex(idx);
    mRefrTable->scrollTo(idx);
    emit refSelected(mRefrModel->recordAt(canvasRow));
}

void CellViewPanel::onRefrTableSelectionChanged(const QModelIndex& current, const QModelIndex&)
{
    if (!current.isValid()) return;
    const int row = current.row();
    if (row < 0 || row >= mRefrModel->count()) return;
    mMapCanvas->setSelectedRows({ row });
    emit refSelected(mRefrModel->recordAt(row));
}

void CellViewPanel::onCellSelected(const QModelIndex& index)
{
    if (!index.isValid())
    {
        mRefrModel->setCell(nullptr);
        mMapCanvas->setReferences({});
        mMapCanvas->clearSelection();
        mMapCanvas->setCellGrid(0, 0);
        return;
    }
    const CellRecord* cell = mCellModel ? mCellModel->recordAt(index.row()) : nullptr;
    if (!cell) {
        // TES3 rows: references live inside the CELL record, not in REFRs.
        const quint32 rowFid = mCellModel ? mCellModel->rowFormId(index.row()) : 0;
        if (rowFid) {
            emit cellSelected(rowFid);
            mRefrModel->setTes3Cell(rowFid);
            mMapCanvas->setReferences(mRefrModel->points());
            qint32 gx = 0, gy = 0;
            mCellModel->rowGrid(index.row(), gx, gy);
            mMapCanvas->setCellGrid(gx, gy);
        } else {
            mRefrModel->setCell(nullptr);
        }
        return;
    }
    emit cellSelected(cell->formId);
    mRefrModel->setCell(cell);
    mMapCanvas->setReferences(mRefrModel->points());
    mMapCanvas->setCellGrid(static_cast<qint32>(cell->cellX), static_cast<qint32>(cell->cellY));
}

void CellViewPanel::onCellDoubleClicked(const QModelIndex& index)
{
    if (!index.isValid() || !mCellModel) return;
    const quint32 fid = mCellModel ? mCellModel->rowFormId(index.row()) : 0;
    if (fid)
    {
        emit cellDoubleClicked(fid);   // MW rows carry their synthetic form id here
    }
}

void CellViewPanel::onRefrTableDoubleClicked(const QModelIndex& index)
{
    if (!index.isValid() || !mRefrModel) return;
    const auto* ref = mRefrModel->recordAt(index.row());
    if (ref)
    {
        emit refDoubleClicked(ref->formId);
        editSelectedRef();
    }
}

void CellViewPanel::onRefrContextMenu(const QPoint& pos)
{
    const auto* ref = currentRef();
    if (!ref) return;

    if (mRefrContextMenu)
        delete mRefrContextMenu;
    mRefrContextMenu = new QMenu(this);

    QAction* editAct = mRefrContextMenu->addAction(tr("Edit..."));
    editAct->setShortcut(QKeySequence(Qt::Key_Return));
    connect(editAct, &QAction::triggered, this, &CellViewPanel::editSelectedRef);

    QAction* dupAct = mRefrContextMenu->addAction(tr("Duplicate"));
    dupAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    connect(dupAct, &QAction::triggered, this, &CellViewPanel::duplicateSelectedRef);

    QAction* delAct = mRefrContextMenu->addAction(tr("Delete"));
    delAct->setShortcut(QKeySequence(Qt::Key_Delete));
    connect(delAct, &QAction::triggered, this, &CellViewPanel::deleteSelectedRef);

    mRefrContextMenu->addSeparator();

    QAction* useInfoAct = mRefrContextMenu->addAction(tr("Use Info..."));
    useInfoAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    connect(useInfoAct, &QAction::triggered, this, &CellViewPanel::useInfoSelectedRef);

    mRefrContextMenu->exec(mRefrTable->viewport()->mapToGlobal(pos));
}

void CellViewPanel::editSelectedRef()
{
    const auto* ref = currentRef();
    if (!ref || !mData) return;

    auto& refrs = mData->getRefrCollection();
    int row = -1;
    for (int i = 0; i < refrs.size(); ++i)
    {
        if (refrs.getRecord(i).get().formId == ref->formId)
        {
            row = i;
            break;
        }
    }
    if (row < 0) return;

    auto session = std::make_unique<openck::TypedRecordEditSession<RefrRecord>>(
        &refrs, row, mData->getUndoStack(), QStringLiteral("Edit Placed Reference"));
    openck::QtFormDialogManager::instance().openOrFocus(
        QStringLiteral("0x%1").arg(ref->formId, 8, 16, QChar('0')),
        QStringLiteral("REFR"),
        std::move(session),
        this,
        mData);
}

void CellViewPanel::deleteSelectedRef()
{
    const auto* ref = currentRef();
    if (!ref || !mData) return;

    auto& refrs = mData->getRefrCollection();
    int row = -1;
    for (int i = 0; i < refrs.size(); ++i)
    {
        if (refrs.getRecord(i).get().formId == ref->formId)
        {
            row = i;
            break;
        }
    }
    if (row < 0) return;

    refrs.removeRecordWithUndo(ref->editorId, mData->getUndoStack());
    if (mCellModel && mCellTable)
        onCellSelected(mCellTable->currentIndex());
}

void CellViewPanel::duplicateSelectedRef()
{
    const auto* ref = currentRef();
    if (!ref || !mData) return;

    auto& refrs = mData->getRefrCollection();
    const QString newId = QString("%1_Copy").arg(ref->editorId.isEmpty() ? QStringLiteral("Ref") : ref->editorId);
    refrs.cloneRecordWithUndo(ref->editorId, newId, mData->getUndoStack());

    int newIdx = refrs.searchId(newId);
    if (newIdx >= 0)
    {
        auto& cloned = refrs.getRecord(newIdx).get();
        cloned.formId = mData->createNewRecord(CkId::Type_Refr_);
        cloned.posX += 64.0f;
        cloned.posY += 64.0f;
        const CellRecord* cell = currentCell();
        if (cell)
        {
            mData->setRefrParentCell(cloned.formId, cell->formId);
        }
    }
    if (mCellModel && mCellTable)
        onCellSelected(mCellTable->currentIndex());
}

void CellViewPanel::useInfoSelectedRef()
{
    const auto* ref = currentRef();
    if (!ref || !mData) return;

    UseInfoDialog dlg(mData, ref->baseId, ref->editorId, this);
    dlg.exec();
}

#include "cellsdialog.moc"
