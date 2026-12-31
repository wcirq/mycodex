#include "workflow_canvas.hpp"
#include "theme.hpp"

#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QJsonArray>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <cmath>

namespace {
struct Palette {
    QColor paper, ink, muted, stroke, accent, mint, amber, fill;
};
Palette colors() {
    if (ThemeManager::instance().dark())
        return {"#1b1d22", "#f0f2f7", "#bbc4d4", "#48505f", "#99baff", "#74d6bf", "#f4be77", "#282c35"};
    return {"#f1f4f9", "#16243b", "#475974", "#bdc8d9", "#2457a6", "#087962", "#925315", "#ffffff"};
}
class Card final : public QGraphicsRectItem {
public:
    Card(QString id, QString title, QString note, QString kind, const QRectF &box,
         QColor tint, bool marked, bool active)
        : QGraphicsRectItem(0, 0, box.width(), box.height()), title_(title), note_(note),
          tint_(tint), marked_(marked), active_(active) {
        setPos(box.topLeft());
        setData(0, id); setData(1, kind);
        setAcceptHoverEvents(true); setFlag(ItemIsSelectable); setCursor(Qt::PointingHandCursor);
        setToolTip((title + "\n" + note).toHtmlEscaped());
        setPen(QPen(tint, 2));
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        const auto c = colors();
        const bool focused = isSelected() || isUnderMouse();
        p->setBrush(c.fill);
        p->setPen(QPen(focused ? c.accent : marked_ ? tint_ : c.stroke, focused ? 2.4 : 1.3));
        p->drawRoundedRect(rect(), 10, 10);
        if (focused || marked_) {
            QColor wash = focused ? c.accent : tint_; wash.setAlpha(focused ? 23 : 12);
            p->setBrush(wash); p->setPen(Qt::NoPen); p->drawRoundedRect(rect(), 10, 10);
        }
        p->setBrush(active_ ? tint_ : c.muted); p->setPen(Qt::NoPen);
        p->drawRoundedRect(QRectF(13, 16, 8, 8), 3, 3);
        QFont f = p->font(); f.setPixelSize(15); f.setWeight(QFont::DemiBold);
        p->setFont(f); p->setPen(active_ ? c.ink : c.muted);
        p->drawText(28, 26, p->fontMetrics().elidedText(title_, Qt::ElideRight, int(rect().width()) - 38));
        f.setPixelSize(13); f.setWeight(QFont::Normal);
        p->setFont(f); p->setPen(c.muted);
        p->drawText(13, 49, p->fontMetrics().elidedText(note_, Qt::ElideRight, int(rect().width()) - 24));
    }
private:
    QString title_, note_;
    QColor tint_;
    bool marked_, active_;
};
}

WorkflowCanvas::WorkflowCanvas(QWidget *parent) : QGraphicsView(parent) {
    setObjectName("workflowCanvas");
    setScene(new QGraphicsScene(this));
    setFrameStyle(QFrame::NoFrame);
    setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    setDragMode(ScrollHandDrag);
    setTransformationAnchor(AnchorUnderMouse);
    connect(scene(), &QGraphicsScene::selectionChanged, this, [this]() {
        if (drawing_ || scene()->selectedItems().isEmpty()) return;
        const QString id = scene()->selectedItems().first()->data(0).toString();
        QTimer::singleShot(0, this, [this, id]() {
            if (onSelect && !id.isEmpty()) onSelect(id);
        });
    });
}
void WorkflowCanvas::zoom(qreal factor) {
    automatic_ = false;
    if (transform().m11() * factor < 0.3 || transform().m11() * factor > 2.6) return;
    scale(factor, factor);
}
void WorkflowCanvas::resizeEvent(QResizeEvent *event) {
    QGraphicsView::resizeEvent(event);
    if (automatic_) fit();
}
void WorkflowCanvas::fit() {
    const auto bounds = sceneRect();
    if (bounds.isEmpty()) return;
    automatic_ = true;
    const qreal factor = qBound(0.72, qMin(viewport()->width() / bounds.width(),
                                         viewport()->height() / bounds.height()), 1.16);
    setTransform(QTransform::fromScale(factor, factor));
    centerOn(bounds.center());
    if (!scene()->selectedItems().isEmpty()) ensureVisible(scene()->selectedItems().first(), 18, 18);
}
void WorkflowCanvas::draw(const QJsonObject &definition, const QJsonObject &plan,
                          const QString &agent, const QString &selected, bool preview) {
    drawing_ = true;
    const auto oldCenter = mapToScene(viewport()->rect().center());
    scene()->clear();
    const Palette c = colors();
    setBackgroundBrush(c.paper); scene()->setBackgroundBrush(c.paper);
    auto card = [&](QString key, QString kind, QString title, QString detail, int x, int y,
                    int w, QColor tint, bool marked = false, bool active = true) {
        auto *item = new Card(key, title, detail, kind, {qreal(x-w/2),qreal(y),qreal(w),64}, tint, marked, active);
        scene()->addItem(item);
        if (key == selected) item->setSelected(true);
    };
    const auto arrow = [this, &c](QList<QPointF> points, bool lit = true, bool dashed = false) {
        const auto color = lit ? c.accent : c.stroke;
        QPainterPath path(points.front());
        for (qsizetype i = 1; i < points.size(); ++i) path.lineTo(points[i]);
        const auto end = points.last();
        const auto unit = QLineF(points.at(points.size()-2), end).unitVector();
        const auto dir = unit.p2() - unit.p1();
        const QPointF side(-dir.y()*4, dir.x()*4);
        auto *line = scene()->addPath(path, QPen(color, lit ? 1.8 : 1.35, dashed ? Qt::DashLine : Qt::SolidLine));
        line->setZValue(lit ? -1 : -2);
        scene()->addPolygon(QPolygonF{end, end-dir*7+side, end-dir*7-side}, Qt::NoPen, color);
    };
    const auto caption = [this, &c](const QString &value, qreal x, qreal y) {
        QFont f = font(); f.setPixelSize(12); f.setWeight(QFont::DemiBold);
        auto *text = scene()->addSimpleText(value, f); text->setBrush(c.muted); text->setPos(x, y);
    };

    const QString branch = plan.value("routeId").toString("fallback");
    QJsonArray routes = definition.value("routes").toArray();
    routes.append(definition.value("fallback").toObject());
    const int n = int(routes.size());
    const int midway = 420;
    card("start", "start", "接收任务", "对话输入  /  定时触发", midway, 14, 208, c.mint);
    caption("01   按顺序匹配首个分支", 14, 46);
    int from = midway;
    for (int i = 0; i < n; ++i) {
        const auto r = routes.at(i).toObject();
        const bool fallback = i == n - 1;
        const QString id = fallback ? QStringLiteral("fallback") : r.value("id").toString();
        const bool current = id == branch;
        const bool enabled = fallback || r.value("enabled").toBool(true);
        const int x = midway + (2*i-n+1)*105;
        if (current) from = x;
        QStringList words;
        for (const auto &word : r.value("keywords").toArray()) words << word.toString();
        const QString trigger = r.value("trigger") == "schedule" ? "定时 · " : r.value("trigger") == "chat" ? "对话 · " : "";
        const QString note = fallback ? QStringLiteral("其他输入") : trigger + (words.isEmpty() ? "任意内容" : words.join(" / "));
        card("route:" + id, "route", (enabled ? (current && preview ? QString("命中 · ") : fallback ? QString() : QString::number(i+1) + "  ") : QString("停用 · "))
             + r.value("name").toString("默认处理"), note, x, 111, 196, c.accent, current, enabled);
        arrow({{midway,78},{midway,94},{qreal(x),94},{qreal(x),110}},current, !enabled);
    }
    const auto agents = plan.value("agents").toArray();
    QJsonArray tools;
    int target = midway;
    bool participating = false;
    bool approval = false;
    QJsonObject sourceNames;
    for (int i = 0; i < agents.size(); ++i) {
        const auto a = agents.at(i).toObject();
        const auto id = a.value("id").toString();
        const bool focused = id == agent;
        const int x = midway + (2*i-int(agents.size())+1)*114;
        if (focused) {
            participating = true; target = x; tools = a.value("capabilityIds").toArray();
            approval = a.value("mayRequireApproval").toBool(true);
            sourceNames = a.value("sourceNames").toObject();
        }
        if (i == 0) arrow({{qreal(from),175},{qreal(from),196},{qreal(x),196},{qreal(x),217}});
        else arrow({{qreal(x-128),250},{qreal(x-102),250}});
        card("agent:"+id,"agent",a.value("name").toString(),
             QString("第 %1 步  ·  %2 项可用能力").arg(i+1).arg(a.value("capabilityIds").toArray().size()),
             x, 218, 200, c.mint, focused);
    }
    if (participating) {
        arrow({{qreal(target),282},{qreal(target),301},{midway,301},{midway,323}},true,true);
        caption("02   所选智能体内部步骤", 14, 309);
        const bool ask = tools.contains("ask_user");
        const bool useTool = tools.size() > (ask ? 1 : 0);
        card("model","model","理解目标与规划","由模型决定下一步",midway,324,208,c.accent);
        card("ask","question","需要澄清",ask ? "等待回答后继续" : "未授权提问工具",133,428,204,c.amber,false,ask);
        QStringList toolNames;
        for (const auto &value : tools) {
            const QString id=value.toString();
            if (id!="ask_user") toolNames << sourceNames.value(id).toString(id);
        }
        card("tool","tool","选择能力",useTool ? toolNames.join(" · ") : "未授权其他能力",midway,428,208,c.mint,false,useTool);
        card("finish","result","完成或说明阻碍",
             agent == agents.last().toObject().value("id").toString() ? "向用户返回答案" : "交给下一位智能体",707,428,204,c.mint);
        if (ask) {
            arrow({{316,356},{133,356},{133,427}});
            arrow({{31,460},{12,460},{12,338},{315,338}},true,true);
        }
        arrow({{524,356},{707,356},{707,427}});
        if (useTool) arrow({{420,388},{420,427}});
        card("approval","gate","按风险审批",approval ? "按授权执行或等待确认" : "当前能力无需审批",133,535,204,c.amber,false,approval);
        card("execute","execute","执行并收集结果","内容、差异或错误",midway,535,208,c.accent,false,useTool);
        card("judge","judge","结合结果再判断","返回模型继续或结束",707,535,204,c.accent,false,useTool);
        if (useTool) {
            if (approval) {
                arrow({{316,460},{274,460},{274,513},{133,513},{133,534}});
                arrow({{235,567},{315,567}});
            }
            arrow({{420,492},{420,534}});
            arrow({{524,567},{604,567}});
            arrow({{809,567},{828,567},{828,337},{525,337}},true,true);
        }
    } else if (!agents.isEmpty()) {
        caption("所选智能体未参与当前分支。请检查启用状态与分支分配。", 244, 336);
    }
    scene()->setSceneRect(scene()->itemsBoundingRect().adjusted(-12,-10,12,14));
    const bool moved = selected != focusId_;
    focusId_ = selected;
    if (automatic_ && moved) fit();
    else centerOn(oldCenter);
    if (moved && !scene()->selectedItems().isEmpty()) ensureVisible(scene()->selectedItems().first(), 16, 16);
    drawing_ = false;
}
