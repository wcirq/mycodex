#pragma once

#include <QColor>
#include <QIcon>
#include <QIconEngine>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QString>
#include <QTransform>

namespace WorkbenchIcons {
namespace detail {

// Keep the paths in a 24-unit square. The engine rasterizes them at the
// requested device resolution, including fractional monitor scales.
struct Glyph {
    QPainterPath outline, fill;
    bool brand = false;
};

inline void star(QPainterPath &path, qreal x, qreal y, qreal r) {
    const qreal shoulder = 0.2 * r;
    path.moveTo(x, y-r);
    path.quadTo(x+shoulder, y-shoulder, x+r, y);
    path.quadTo(x+shoulder, y+shoulder, x, y+r);
    path.quadTo(x-shoulder, y+shoulder, x-r, y);
    path.quadTo(x-shoulder, y-shoulder, x, y-r);
    path.closeSubpath();
}

inline Glyph glyph(const QString &name) {
    Glyph g;
    auto &p = g.outline;
    auto line = [&](qreal x, qreal y, qreal u, qreal v) {
        p.moveTo(x,y);
        p.lineTo(u,v);
    };
    auto box = [&](qreal x, qreal y, qreal w, qreal h, qreal radius) {
        p.addRoundedRect(QRectF(x,y,w,h), radius,radius);
    };
    auto circle = [&](qreal x, qreal y, qreal r) {
        p.addEllipse(QPointF(x,y),r,r);
    };
    auto dot = [&](qreal x, qreal y, qreal r) {
        g.fill.addEllipse(QPointF(x,y),r,r);
    };

    if (name == "brand") {
        g.brand = true;
        line(5.2,8.3, 9.6,12.4); p.lineTo(5.2,16.5);
        line(12.6,16.5, 18.6,16.5);
        star(g.fill, 16.9,7.6,4.1);
        dot(12.7,4.8,0.7);
    } else if (name == "panel") {
        box(2.5,4,19,16,3);
        line(9,4,9,20);
    } else if (name == "compose") {
        p.moveTo(11,4); p.lineTo(6.5,4); p.quadTo(3,4,3,7.5);
        p.lineTo(3,17.5); p.quadTo(3,21,6.5,21);
        p.lineTo(16.5,21); p.quadTo(20,21,20,17.5); p.lineTo(20,13);
        p.moveTo(8.5,15.5); p.lineTo(9.4,11.8); p.lineTo(18,3.2);
        p.cubicTo(20,1.2,22.8,4,20.8,6);
        p.lineTo(12.2,14.6); p.closeSubpath();
        line(16.4,4.8,19.2,7.6);
    } else if (name == "rename") {
        p.moveTo(4,16); p.lineTo(15.8,4.2); p.quadTo(17.8,2.2,19.8,4.2);
        p.quadTo(21.8,6.2,19.8,8.2); p.lineTo(8,20); p.lineTo(3,21); p.closeSubpath();
        line(14.5,5.5,18.5,9.5); line(12,20.5,21,20.5);
    } else if (name == "trash") {
        line(3,6,21,6); p.moveTo(9,6); p.lineTo(9,3); p.lineTo(15,3); p.lineTo(15,6);
        p.moveTo(5.5,6); p.lineTo(6.5,19); p.quadTo(6.5,21,8.5,21);
        p.lineTo(15.5,21); p.quadTo(17.5,21,17.5,19); p.lineTo(18.5,6);
        line(10,10,10,17); line(14,10,14,17);
    } else if (name == "search") {
        circle(10.5,10.5,7.2);
        line(15.8,15.8,21,21);
    } else if (name == "folder" || name == "folderPlus") {
        p.moveTo(2.5,7); p.quadTo(2.5,4,5.5,4);
        p.lineTo(9,4); p.lineTo(12,7); p.lineTo(18.5,7);
        p.quadTo(21.5,7,21.5,10); p.lineTo(21.5,17);
        p.quadTo(21.5,20,18.5,20); p.lineTo(5.5,20);
        p.quadTo(2.5,20,2.5,17); p.closeSubpath();
        if (name == "folderPlus") {
            line(9,13.5,15,13.5); line(12,10.5,12,16.5);
        }
    } else if (name == "clock") {
        circle(12,12,9.25);
        line(12,6.5,12,12.2); p.lineTo(16,14.6);
    } else if (name == "settings") {
        QTransform rotation;
        rotation.translate(12,12);
        for (int i = 0; i < 8; ++i) {
            const auto start = rotation.map(QPointF(-2.8,-7.4));
            if (!i) p.moveTo(start); else p.lineTo(start);
            p.lineTo(rotation.map(QPointF(-1.8,-9.8)));
            p.lineTo(rotation.map(QPointF(1.8,-9.8)));
            p.lineTo(rotation.map(QPointF(2.8,-7.4)));
            rotation.rotate(45);
        }
        p.closeSubpath();
        circle(12,12,3.25);
    } else if (name == "workflow") {
        box(2,9,6,6,1.6); box(15.5,2.5,6,6,1.6); box(15.5,15.5,6,6,1.6);
        line(8,12,11.7,12);
        p.moveTo(15.5,5.5); p.lineTo(13.7,5.5); p.quadTo(11.7,5.5,11.7,7.5);
        p.lineTo(11.7,16.5); p.quadTo(11.7,18.5,13.7,18.5); p.lineTo(15.5,18.5);
    } else if (name == "blocks") {
        box(3,3.5,7,7,1.7); box(3,14,7,7,1.7); box(13.5,14,7,7,1.7);
        line(17.6,2,22,6.4); p.lineTo(17.6,10.8); p.lineTo(13.2,6.4); p.closeSubpath();
    } else if (name == "plus") {
        line(12,4,12,20); line(4,12,20,12);
    } else if (name == "paperclip") {
        p.moveTo(20.9,10.2); p.lineTo(11.6,19.5);
        p.cubicTo(6.5,24.6,-0.6,17.4,4.5,12.3);
        p.lineTo(13.1,3.7); p.cubicTo(16.6,0.2,21.6,5.2,18.1,8.7);
        p.lineTo(9.5,17.3); p.cubicTo(7.8,19,5.5,16.7,7.2,15); p.lineTo(15.3,6.9);
    } else if (name == "screenshot") {
        line(3,8,3,4); p.lineTo(8,4);
        line(16,4,21,4); p.lineTo(21,8);
        line(21,16,21,20); p.lineTo(16,20);
        line(8,20,3,20); p.lineTo(3,16);
        circle(12,12,3.8);
    } else if (name == "send") {
        line(12,20,12,4);
        line(5.2,10.8,12,4); p.lineTo(18.8,10.8);
    } else if (name == "stop") {
        g.fill.addRoundedRect(QRectF(5,5,14,14),3,3);
    } else if (name == "shield") {
        p.moveTo(12,2); p.quadTo(15.4,4.4,20,5.4);
        p.lineTo(20,10.6); p.quadTo(20,17.8,12,22);
        p.quadTo(4,17.8,4,10.6); p.lineTo(4,5.4); p.quadTo(8.6,4.4,12,2);
        p.closeSubpath();
        line(8.4,11.8,11,14.4); p.lineTo(15.8,9.6);
    } else if (name == "model") {
        line(12,2,20.5,7); p.lineTo(20.5,17); p.lineTo(12,22);
        p.lineTo(3.5,17); p.lineTo(3.5,7); p.closeSubpath();
        line(3.5,7,12,12); p.lineTo(20.5,7);
        line(12,12,12,22);
    } else if (name == "down") {
        line(6.5,9,12,14.5); p.lineTo(17.5,9);
    } else if (name == "right") {
        line(9,6.5,14.5,12); p.lineTo(9,17.5);
    } else if (name == "copy") {
        box(8.5,8.5,12.5,12.5,2.5);
        p.moveTo(5,15.5); p.quadTo(3,15.5,3,13.5); p.lineTo(3,5.5);
        p.quadTo(3,3,5.5,3); p.lineTo(13.5,3); p.quadTo(15.5,3,15.5,5);
    } else if (name == "branch") {
        circle(6,5,2.6); circle(6,19,2.6); circle(18,5,2.6);
        line(6,7.6,6,16.4);
        p.moveTo(18,7.6); p.cubicTo(18,14.5,8.5,10,6,16.4);
    } else if (name == "retry") {
        p.moveTo(4,9.5); p.cubicTo(7,-0.5,20.5,2,20.5,12);
        p.cubicTo(20.5,22,7.2,24.1,4,15);
        line(3.6,4,3.6,9.8); p.lineTo(9.4,9.8);
    } else if (name == "check") {
        line(4.5,12.5,9.4,17.4); p.lineTo(20,6.8);
    } else if (name == "warning") {
        p.moveTo(10.3,4.5); p.quadTo(12,1.4,13.7,4.5); p.lineTo(21.4,18);
        p.quadTo(22.8,20.5,19.8,20.5); p.lineTo(4.2,20.5);
        p.quadTo(1.2,20.5,2.6,18); p.closeSubpath();
        line(12,9,12,13.2); dot(12,16.6,1);
    } else if (name == "close") {
        line(6,6,18,18); line(18,6,6,18);
    } else if (name == "terminal") {
        box(2,4,20,16,3);
        line(6,9,9.3,12); p.lineTo(6,15);
        line(12.6,15,17,15);
    } else if (name == "code") {
        line(7,6.8,2,12); p.lineTo(7,17.2);
        line(17,6.8,22,12); p.lineTo(17,17.2);
        line(14,4,10,20);
    } else if (name == "files") {
        line(8,16.5,8,2.5); p.lineTo(16.2,2.5); p.lineTo(21,7.3);
        p.lineTo(21,16.5); p.closeSubpath();
        line(16,3,16,7.5); p.lineTo(20.5,7.5);
        line(3,7.5,3,19.5); p.quadTo(3,21.5,5,21.5); p.lineTo(16,21.5);
    } else if (name == "globe") {
        circle(12,12,9.4);
        p.addEllipse(QPointF(12,12),4.15,9.4);
        line(2.6,12,21.4,12);
    } else if (name == "arrowDown") {
        line(12,4,12,20);
        line(5.2,13.2,12,20); p.lineTo(18.8,13.2);
    } else if (name == "more") {
        for (int x : {5,12,19}) dot(x,12,1.65);
    } else if (name == "sparkle") {
        star(p,10,14,8.25); star(g.fill,18.3,5.7,4.9);
    }
    return g;
}

class Engine final : public QIconEngine {
public:
    Engine(const Glyph &shape, const QColor &ink) : shape_(shape), ink_(ink) {}
    QIconEngine *clone() const override { return new Engine(shape_,ink_); }
    QSize actualSize(const QSize &size, QIcon::Mode, QIcon::State) override {
        const int side = qMin(size.width(),size.height());
        return QSize(side,side);
    }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        if (rect.isEmpty()) return;
        const auto side = qMin(rect.width(),rect.height());
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.x()+(rect.width()-side)/2., rect.y()+(rect.height()-side)/2.);
        painter->scale(side/24.,side/24.);
        if (mode == QIcon::Disabled) painter->setOpacity(painter->opacity()*0.48);
        if (shape_.brand) {
            QLinearGradient background(2,0,21,24);
            background.setColorAt(0,QColor("#5571fb"));
            background.setColorAt(0.55,QColor("#5947e4"));
            background.setColorAt(1,QColor("#843ddb"));
            painter->setPen(Qt::NoPen);
            painter->setBrush(background);
            painter->drawRoundedRect(QRectF(0,0,24,24),6.2,6.2);
        }
        const QColor color = shape_.brand ? QColor(Qt::white) : ink_;
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(color,shape_.brand ? 2.35 : 1.85,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter->drawPath(shape_.outline);
        painter->fillPath(shape_.fill,color);
        painter->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        if (size.isEmpty()) return {};
        QPixmap result(actualSize(size,mode,state));
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter,result.rect(),mode,state);
        painter.end();
        return result;
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        // Prior to Qt 6.8 QIcon supplied an already scaled pixel size.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        auto result = pixmap(size*scale,mode,state);
#else
        auto result = pixmap(size,mode,state);
#endif
        result.setDevicePixelRatio(scale);
        return result;
    }
private:
    Glyph shape_;
    QColor ink_;
};

} // namespace detail

inline QIcon icon(const QString &name, const QColor &ink) {
    const auto shape = detail::glyph(name);
    if (shape.outline.isEmpty() && shape.fill.isEmpty()) return {};
    return QIcon(new detail::Engine(shape,ink));
}

} // namespace WorkbenchIcons
