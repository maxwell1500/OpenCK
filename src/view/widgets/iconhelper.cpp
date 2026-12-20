#include "iconhelper.hpp"
#include "../window/thememanager.hpp"

#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace openck {

namespace {

class VectorIconEngine : public QIconEngine
{
public:
    explicit VectorIconEngine(QString name) : m_name(std::move(name)) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const bool dark = ThemeManager::isDarkTheme();
        QColor color = dark ? QColor(0xd4, 0xd4, 0xd4) : QColor(0x33, 0x33, 0x33);
        if (mode == QIcon::Disabled)
            color = dark ? QColor(0x60, 0x60, 0x60) : QColor(0xa0, 0xa0, 0xa0);
        else if (mode == QIcon::Active || mode == QIcon::Selected || state == QIcon::On)
            color = dark ? QColor(0xff, 0xff, 0xff) : QColor(0x00, 0x5f, 0xb8);

        // Semantic icon accents for status icons
        if (m_name == QLatin1String("warning") && mode != QIcon::Disabled)
            color = dark ? QColor(0xdc, 0xdc, 0xaa) : QColor(0xb8, 0x6e, 0x00);
        else if (m_name == QLatin1String("error") && mode != QIcon::Disabled)
            color = dark ? QColor(0xf4, 0x87, 0x71) : QColor(0xc4, 0x2b, 0x1c);
        else if (m_name == QLatin1String("validate") && mode != QIcon::Disabled)
            color = dark ? QColor(0x4e, 0xc9, 0xb0) : QColor(0x10, 0x7c, 0x10);
        else if (m_name == QLatin1String("play") && mode != QIcon::Disabled)
            color = dark ? QColor(0x4e, 0xc9, 0xb0) : QColor(0x10, 0x7c, 0x10);

        const qreal s = qMin(rect.width(), rect.height());
        const qreal ox = rect.x() + (rect.width() - s) * 0.5;
        const qreal oy = rect.y() + (rect.height() - s) * 0.5;
        painter->translate(ox, oy);
        painter->scale(s / 24.0, s / 24.0);

        QPen pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);

        drawGlyph(painter, color);
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }

    QIconEngine* clone() const override { return new VectorIconEngine(m_name); }

private:
    void drawGlyph(QPainter* p, const QColor& color) const
    {
        if (m_name == QLatin1String("new"))
        {
            QPainterPath path;
            path.moveTo(6, 3); path.lineTo(14, 3); path.lineTo(19, 8);
            path.lineTo(19, 21); path.lineTo(6, 21); path.closeSubpath();
            p->drawPath(path);
            p->drawLine(14, 3, 14, 8); p->drawLine(14, 8, 19, 8);
            p->drawLine(12, 12, 12, 18); p->drawLine(9, 15, 15, 15);
        }
        else if (m_name == QLatin1String("open"))
        {
            QPainterPath path;
            path.moveTo(3, 6); path.lineTo(9, 6); path.lineTo(11, 9);
            path.lineTo(21, 9); path.lineTo(21, 19); path.lineTo(3, 19); path.closeSubpath();
            p->drawPath(path);
        }
        else if (m_name == QLatin1String("save"))
        {
            p->drawRoundedRect(QRectF(4, 4, 16, 16), 2, 2);
            p->drawRect(QRectF(7, 4, 8, 5));
            p->drawRect(QRectF(7, 13, 10, 7));
        }
        else if (m_name == QLatin1String("save-all"))
        {
            p->drawRoundedRect(QRectF(3, 6, 14, 14), 2, 2);
            p->drawRect(QRectF(6, 6, 7, 4));
            p->drawRect(QRectF(6, 14, 8, 6));
            p->drawLine(7, 3, 20, 3);
            p->drawLine(20, 3, 20, 16);
        }
        else if (m_name == QLatin1String("preferences"))
        {
            p->drawEllipse(QPointF(12, 12), 3.5, 3.5);
            for (int i = 0; i < 8; ++i)
            {
                p->save();
                p->translate(12, 12);
                p->rotate(i * 45.0);
                p->drawLine(QPointF(0, -6.5), QPointF(0, -9.2));
                p->restore();
            }
            p->drawEllipse(QPointF(12, 12), 6.5, 6.5);
        }
        else if (m_name == QLatin1String("undo"))
        {
            p->drawLine(5, 9, 9, 5);
            p->drawLine(5, 9, 9, 13);
            QPainterPath arc;
            arc.moveTo(5, 9);
            arc.lineTo(14, 9);
            arc.arcTo(QRectF(9, 9, 10, 10), 90, -180);
            arc.lineTo(8, 19);
            p->drawPath(arc);
        }
        else if (m_name == QLatin1String("redo"))
        {
            p->drawLine(19, 9, 15, 5);
            p->drawLine(19, 9, 15, 13);
            QPainterPath arc;
            arc.moveTo(19, 9);
            arc.lineTo(10, 9);
            arc.arcTo(QRectF(5, 9, 10, 10), 90, 180);
            arc.lineTo(16, 19);
            p->drawPath(arc);
        }
        else if (m_name == QLatin1String("select"))
        {
            QPainterPath arrow;
            arrow.moveTo(6, 4); arrow.lineTo(6, 18); arrow.lineTo(10.5, 14.5);
            arrow.lineTo(13.5, 20); arrow.lineTo(16, 18.8); arrow.lineTo(13, 13.5);
            arrow.lineTo(18, 13); arrow.closeSubpath();
            p->drawPath(arrow);
        }
        else if (m_name == QLatin1String("move"))
        {
            p->drawLine(12, 3, 12, 21); p->drawLine(3, 12, 21, 12);
            p->drawLine(12, 3, 9.5, 5.5); p->drawLine(12, 3, 14.5, 5.5);
            p->drawLine(12, 21, 9.5, 18.5); p->drawLine(12, 21, 14.5, 18.5);
            p->drawLine(3, 12, 5.5, 9.5); p->drawLine(3, 12, 5.5, 14.5);
            p->drawLine(21, 12, 18.5, 9.5); p->drawLine(21, 12, 18.5, 14.5);
        }
        else if (m_name == QLatin1String("rotate"))
        {
            p->drawArc(QRectF(4, 4, 16, 16), 30 * 16, 300 * 16);
            p->drawLine(19, 5, 19, 10);
            p->drawLine(19, 10, 14, 10);
        }
        else if (m_name == QLatin1String("scale"))
        {
            p->drawRect(QRectF(4, 11, 9, 9));
            p->drawLine(13, 11, 19, 5);
            p->drawLine(14, 5, 19, 5);
            p->drawLine(19, 5, 19, 10);
        }
        else if (m_name == QLatin1String("snap-grid") || m_name == QLatin1String("grid"))
        {
            p->drawRect(QRectF(4, 4, 16, 16));
            p->drawLine(10, 4, 10, 20); p->drawLine(15, 4, 15, 20);
            p->drawLine(4, 10, 20, 10); p->drawLine(4, 15, 20, 15);
        }
        else if (m_name == QLatin1String("snap-angle"))
        {
            p->drawLine(5, 19, 19, 19);
            p->drawLine(5, 19, 16, 6);
            p->drawArc(QRectF(-2, 12, 14, 14), 0, 52 * 16);
        }
        else if (m_name == QLatin1String("landscape"))
        {
            QPainterPath mtn;
            mtn.moveTo(3, 19); mtn.lineTo(9, 8); mtn.lineTo(13.5, 15);
            mtn.lineTo(16.5, 11); mtn.lineTo(21, 19); mtn.closeSubpath();
            p->drawPath(mtn);
        }
        else if (m_name == QLatin1String("navmesh"))
        {
            QPainterPath tri;
            tri.moveTo(12, 4); tri.lineTo(20, 19); tri.lineTo(4, 19); tri.closeSubpath();
            p->drawPath(tri);
            p->drawLine(12, 4, 12, 14);
            p->drawLine(4, 19, 12, 14);
            p->drawLine(20, 19, 12, 14);
        }
        else if (m_name == QLatin1String("wireframe"))
        {
            p->drawRect(QRectF(4, 8, 11, 11));
            p->drawRect(QRectF(9, 4, 11, 11));
            p->drawLine(4, 8, 9, 4); p->drawLine(15, 8, 20, 4);
            p->drawLine(4, 19, 9, 15); p->drawLine(15, 19, 20, 15);
        }
        else if (m_name == QLatin1String("sky") || m_name == QLatin1String("light"))
        {
            p->drawEllipse(QPointF(12, 12), 4.2, 4.2);
            for (int i = 0; i < 8; ++i)
            {
                p->save();
                p->translate(12, 12);
                p->rotate(i * 45.0);
                p->drawLine(QPointF(0, -7.0), QPointF(0, -9.5));
                p->restore();
            }
        }
        else if (m_name == QLatin1String("bounds"))
        {
            p->drawLine(4, 8, 4, 4); p->drawLine(4, 4, 8, 4);
            p->drawLine(16, 4, 20, 4); p->drawLine(20, 4, 20, 8);
            p->drawLine(4, 16, 4, 20); p->drawLine(4, 20, 8, 20);
            p->drawLine(16, 20, 20, 20); p->drawLine(20, 20, 20, 16);
        }
        else if (m_name == QLatin1String("collision"))
        {
            QPainterPath shield;
            shield.moveTo(12, 3); shield.lineTo(19, 6); shield.lineTo(19, 12);
            shield.quadTo(19, 18, 12, 21); shield.quadTo(5, 18, 5, 12);
            shield.lineTo(5, 6); shield.closeSubpath();
            p->drawPath(shield);
        }
        else if (m_name == QLatin1String("object-window"))
        {
            p->drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
            p->drawLine(9, 4, 9, 20);
            p->drawLine(3, 9, 21, 9);
        }
        else if (m_name == QLatin1String("cell-view"))
        {
            p->drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
            p->drawLine(3, 10, 21, 10);
            p->drawLine(11, 10, 11, 20);
        }
        else if (m_name == QLatin1String("preview"))
        {
            QPainterPath eye;
            eye.moveTo(2.5, 12);
            eye.quadTo(12, 4, 21.5, 12);
            eye.quadTo(12, 20, 2.5, 12);
            p->drawPath(eye);
            p->drawEllipse(QPointF(12, 12), 3, 3);
        }
        else if (m_name == QLatin1String("validate"))
        {
            p->drawEllipse(QPointF(12, 12), 9, 9);
            p->drawLine(8, 12.5, 11, 15.5);
            p->drawLine(11, 15.5, 16.5, 9.5);
        }
        else if (m_name == QLatin1String("play"))
        {
            QPainterPath tri;
            tri.moveTo(7, 4.5);
            tri.lineTo(19, 12);
            tri.lineTo(7, 19.5);
            tri.closeSubpath();
            p->setBrush(color);
            p->drawPath(tri);
        }
        else if (m_name == QLatin1String("checkout"))
        {
            p->drawLine(12, 4, 12, 16);
            p->drawLine(8, 12, 12, 16); p->drawLine(16, 12, 12, 16);
            p->drawLine(5, 19, 19, 19);
        }
        else if (m_name == QLatin1String("checkin"))
        {
            p->drawLine(12, 16, 12, 4);
            p->drawLine(8, 8, 12, 4); p->drawLine(16, 8, 12, 4);
            p->drawLine(5, 19, 19, 19);
        }
        else if (m_name == QLatin1String("search"))
        {
            p->drawEllipse(QPointF(10.5, 10.5), 6.2, 6.2);
            p->drawLine(15.2, 15.2, 20, 20);
        }
        else if (m_name == QLatin1String("filter"))
        {
            QPainterPath f;
            f.moveTo(3, 5); f.lineTo(21, 5); f.lineTo(14, 13);
            f.lineTo(14, 19); f.lineTo(10, 17); f.lineTo(10, 13); f.closeSubpath();
            p->drawPath(f);
        }
        else if (m_name == QLatin1String("columns"))
        {
            p->drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
            p->drawLine(9, 4, 9, 20);
            p->drawLine(15, 4, 15, 20);
        }
        else if (m_name == QLatin1String("warning"))
        {
            QPainterPath tri;
            tri.moveTo(12, 3.5); tri.lineTo(21, 19.5); tri.lineTo(3, 19.5); tri.closeSubpath();
            p->drawPath(tri);
            p->drawLine(12, 9.5, 12, 14);
            p->setBrush(color);
            p->drawEllipse(QPointF(12, 16.8), 0.9, 0.9);
        }
        else if (m_name == QLatin1String("error"))
        {
            p->drawEllipse(QPointF(12, 12), 9, 9);
            p->drawLine(8.5, 8.5, 15.5, 15.5);
            p->drawLine(15.5, 8.5, 8.5, 15.5);
        }
        else
        {
            p->drawRoundedRect(QRectF(5, 5, 14, 14), 3, 3);
        }
    }

    QString m_name;
};

} // namespace

QIcon IconHelper::icon(const QString& name)
{
    return QIcon(new VectorIconEngine(name));
}

} // namespace openck
