#include "workflow_canvas.hpp"
#include "theme.hpp"

#include <QGraphicsEllipseItem>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScopedValueRollback>
#include <QWheelEvent>
#include <cmath>

namespace {
struct Colors {
    QColor paper, grid, card, ink, sub, outline, wire, blue, teal, violet, orange;
};
Colors colors() {
    if (ThemeManager::instance().dark())
        return {"#181c24","#333946","#252b36","#f3f6fb","#c1cad8","#444f60","#7789a5",
                "#8db9ff","#65d8bf","#c6a4fa","#ffbf77"};
    return {"#f5f7fb","#d4dce9","#ffffff","#142239","#495a74","#c4cede","#899dba",
            "#275ecc","#08766a","#7541b6","#ad5506"};
}
QColor tone(const QString &type) {
    const auto c=colors();
    if (type=="condition") return c.violet;
    if (type=="loop") return c.orange;
    return type=="agent" ? c.blue : c.teal;
}

QPainterPath pathFor(QPointF a, QPointF b, qreal upper) {
    const qreal gap = b.x()-a.x();
    QPainterPath path(a);
    if (gap >= 22) {
        path.cubicTo(a+QPointF(gap*0.52,0), b-QPointF(gap*0.52,0), b);
    } else if (gap < -100 && b.y()-a.y() > 135) {
        // In a vertically stacked loop the outbound edge uses the space
        // between cards; the return edge is drawn outside the whole group.
        const qreal mid=(a.y()+b.y())/2;
        const qreal left=b.x()-24, right=a.x()+22;
        path.quadTo(right,a.y(),right,a.y()+20);
        path.lineTo(right,mid-16); path.quadTo(right,mid,right-16,mid);
        path.lineTo(left+16,mid); path.quadTo(left,mid,left,mid+16);
        path.lineTo(left,b.y()-20); path.quadTo(left,b.y(),b.x(),b.y());
    } else {
        // Offset the return track from the outgoing loop body so each wire
        // can be selected independently even with vertically aligned cards.
        const qreal left=b.x()-24, right=a.x()+(gap < -100 && a.y()-b.y()>135 ? 43 : 24);
        path.quadTo(right,a.y(),right,a.y()-20);
        path.lineTo(right,upper+16); path.quadTo(right,upper,right-16,upper);
        path.lineTo(left+16,upper); path.quadTo(left,upper,left,upper+16);
        path.lineTo(left,b.y()-20); path.quadTo(left,b.y(),b.x(),b.y());
    }
    return path;
}

class Port final : public QGraphicsEllipseItem {
public:
    Port(QGraphicsItem *parent, const QString &name, const QPointF &at, const QString &description)
        : QGraphicsEllipseItem(-10,-10,20,20,parent) {
        setPos(at);
        setData(0,parent->data(0)); setData(1,name.isEmpty() ? "input" : "output"); setData(2,name);
        setAcceptedMouseButtons(Qt::NoButton);
        setAcceptHoverEvents(true);
        setCursor(name.isEmpty() ? Qt::PointingHandCursor : Qt::CrossCursor);
        setToolTip(description.toHtmlEscaped());
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        const auto c = colors();
        const auto color = data(1)=="output" ? tone(parentItem()->data(1).toString()) : c.wire;
        const qreal radius = isUnderMouse() ? 7 : 5;
        p->setPen(QPen(color,2)); p->setBrush(isUnderMouse() ? color : c.card);
        p->drawEllipse(QPointF(),radius,radius);
    }
};

void drawSymbol(QPainter *p, const QString &kind) {
    p->save();
    const auto tint=tone(kind);
    QColor bg=tint; bg.setAlpha(31);
    p->setPen(Qt::NoPen); p->setBrush(bg);
    p->drawRoundedRect(QRectF(13,13,31,31),8,8);
    p->translate(28.5,28.5);
    p->setPen(QPen(tint,1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    if (kind=="condition") {
        p->drawLine(-7,0,-2,0); p->drawLine(-2,0,-2,-6); p->drawLine(-2,0,-2,6);
        for (int y : {-6,6}) {
            p->drawLine(-2,y,4,y); p->drawEllipse(QPointF(6,y),2,2);
        }
    } else if (kind=="loop") {
        p->drawArc(QRectF(-7,-7,14,14),30*16,290*16);
        p->drawPolyline(QPolygonF{{3,-4},{7,-3},{8,-8}});
    } else if (kind=="agent") {
        p->drawRoundedRect(QRectF(-8,-5,16,12),4,4);
        p->drawLine(0,-5,0,-8); p->drawLine(-3,0,-3,2); p->drawLine(3,0,3,2);
    } else if (kind=="start") {
        p->drawPolygon(QPolygonF{{-4,-7},{7,0},{-4,7}});
    } else {
        p->drawEllipse(QPointF(),8,8);
        p->drawPolyline(QPolygonF{{-4,0},{-1,3},{4,-3}});
    }
    p->restore();
}

class Card final : public QGraphicsRectItem {
public:
    Card(const QJsonObject &node, const QJsonArray &exits, const QJsonObject &agent)
        : type(node.value("type").toString()), title(node.value("name").toString()),
          enabled(node.value("enabled").toBool(true)) {
        const bool condition = type=="condition";
        const bool loop = type=="loop";
        const qreal w = condition ? 232 : 208;
        const qreal h = condition ? 64+32*exits.size() : loop ? 124 : 90;
        setRect(0,0,w,h);
        setPos(node.value("x").toDouble(),node.value("y").toDouble());
        setData(0,node.value("id").toString()); setData(1,type);
        setFlags(ItemIsMovable|ItemIsSelectable|ItemSendsGeometryChanges);
        setAcceptHoverEvents(true); setCursor(Qt::OpenHandCursor);
        setToolTip((title+"\n"+node.value("prompt").toString().left(300)).trimmed().toHtmlEscaped());
        if (type!="start") input = new Port(this,{},QPointF(0,h/2),"可从其他节点连入");
        auto add = [&](const QString &port, qreal y, const QString &text){
            auto *item = new Port(this,port,QPointF(w,y),text+"\n从这里拖到目标节点，已有连线会改接");
            outputs.insert(port,item);
        };
        if (condition) {
            tag="模型判断  /  "+QString::number(exits.size())+" 个分支";
            for (int i=0;i<exits.size();++i) {
                const auto e=exits.at(i).toObject();
                auto description=e.value("label").toString();
                if (!e.value("enabled").toBool(true)) description="停用 · "+description;
                else if (e.value("trigger")=="chat") description="对话 · "+description;
                else if (e.value("trigger")=="schedule") description="定时 · "+description;
                labels.append(description);
                add(e.value("port").toString(),71+32*i,description);
            }
        } else if (loop) {
            tag=QString("模型判断  /  至多 %1 轮").arg(node.value("maxIterations").toInt());
            labels={"退出循环","继续执行"};
            add("exit",71,labels.first()); add("body",103,labels.last());
        } else {
            if (type!="end") add("next",h/2,"下一步");
            if (type=="agent") {
                tag=enabled ? (node.value("providerId").toString().isEmpty() ? "智能体  /  继承模型" : "智能体  /  指定模型") : "智能体  /  已停用";
                const auto tools=agent.value("capabilityIds").toArray();
                note=!enabled ? "跳过此节点" : agent.isEmpty() ? "等待校验" : tools.isEmpty() ? "仅调用模型"
                    : QString("%1 项能力  ·  %2").arg(tools.size()).arg(agent.value("mayRequireApproval").toBool() ? "按风险审批" : "可直接调用");
            } else {
                tag=type=="start" ? "输入" : "输出";
                note=type=="start" ? "对话或定时任务" : "返回本轮结果";
            }
        }
    }
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override {
        if (change==ItemPositionChange) {
            const auto v=value.toPointF();
            return QPointF(qBound(-20000,qRound(v.x()),20000),qBound(-20000,qRound(v.y()),20000));
        }
        if (change==ItemPositionHasChanged && moved) moved();
        return QGraphicsRectItem::itemChange(change,value);
    }
    QRectF boundingRect() const override { return rect().adjusted(-4,-4,4,6); }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        const auto c=colors();
        const bool focused=isSelected() || target;
        const QColor color=enabled ? tone(type) : c.sub;
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(9,20,39,21)); p->drawRoundedRect(rect().translated(0,3),14,14);
        p->setBrush(c.card);
        p->setPen(QPen(focused ? c.blue : isUnderMouse() ? color : c.outline, focused ? 2.5 : 1.3));
        p->drawRoundedRect(rect(),13,13);
        drawSymbol(p,type);
        QFont font=p->font();
        auto write=[&](int x,int y,int size,QColor pen,QString text,bool strong=false){
            font.setPixelSize(size); font.setWeight(strong ? QFont::DemiBold : QFont::Normal);
            p->setFont(font); p->setPen(pen);
            p->drawText(x,y,p->fontMetrics().elidedText(text.simplified(),Qt::ElideRight,int(rect().width())-x-14));
        };
        write(54,26,15,enabled ? c.ink : c.sub,title,true);
        write(54,44,12,color,tag);
        if (!note.isEmpty()) write(15,73,13,c.sub,note);
        for (int i=0;i<labels.size();++i) {
            QColor tint=color; tint.setAlpha(18);
            p->setPen(Qt::NoPen); p->setBrush(tint);
            p->drawRoundedRect(QRectF(12,58+i*32,rect().width()-24,26),6,6);
            write(19,76+i*32,13,c.ink,labels.at(i));
        }
    }
    QHash<QString,Port *> outputs;
    Port *input=nullptr;
    std::function<void()> moved;
    bool target=false;
private:
    QString type,title,tag,note;
    QStringList labels;
    bool enabled;
};

class Wire final : public QGraphicsPathItem {
public:
    Wire(Port *a, Port *b, const QJsonObject &e) : output(a),input(b),enabled(e.value("enabled").toBool(true)) {
        const auto from=e.value("from").toString(), to=e.value("to").toString();
        setData(0,"edge:"+from+":"+e.value("port").toString("next")); setData(1,"edge");
        setData(2,from); setData(3,to);
        setFlag(ItemIsSelectable); setZValue(-1);
        setAcceptHoverEvents(true); setCursor(Qt::PointingHandCursor);
        setToolTip(e.value("label").toString("点击修改连线").toHtmlEscaped());
        setPen(QPen(Qt::transparent,15));
        position();
    }
    void position() {
        const auto a=output->scenePos()+QPointF(5,0);
        const auto b=input->scenePos()-QPointF(7,0);
        const qreal top=qMin(input->parentItem()->y(),output->parentItem()->y())-28;
        setPath(pathFor(a,b,top));
    }
    void paint(QPainter *p,const QStyleOptionGraphicsItem *,QWidget *) override {
        const auto c=colors();
        const bool hot=isSelected() || isUnderMouse() || active;
        const QColor color=hot ? c.blue : c.wire;
        p->setPen(QPen(color,hot ? 2.7 : 1.9,enabled ? Qt::SolidLine : Qt::DashLine));
        p->setBrush(Qt::NoBrush); p->drawPath(path());
        p->setPen(Qt::NoPen); p->setBrush(color);
        const auto tip=path().currentPosition();
        p->drawPolygon(QPolygonF{tip,tip-QPointF(8,4),tip-QPointF(8,-4)});
    }
    bool active=false;
private:
    Port *output, *input;
    bool enabled;
};
Card *cardFor(QGraphicsItem *item) {
    if (auto *port=dynamic_cast<Port *>(item)) item=port->parentItem();
    return dynamic_cast<Card *>(item);
}
}

WorkflowCanvas::WorkflowCanvas(QWidget *parent) : QGraphicsView(parent) {
    setObjectName("workflowCanvas");
    setScene(new QGraphicsScene(this));
    setSceneRect(-20500,-20500,42000,42000);
    setFrameStyle(QFrame::NoFrame);
    setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    setDragMode(ScrollHandDrag); setTransformationAnchor(AnchorUnderMouse);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(scene(),&QGraphicsScene::selectionChanged,this,[this]{
        if (drawing_ || scene()->selectedItems().isEmpty()) return;
        updateFocus();
        if (onSelect) onSelect(scene()->selectedItems().first()->data(0).toString());
    });
}
void WorkflowCanvas::drawBackground(QPainter *p,const QRectF &area) {
    const auto c=colors();
    p->fillRect(area,c.paper);
    const int d=transform().m11()<0.55 ? 48 : 24;
    p->setPen(QPen(c.grid,1.8,Qt::SolidLine,Qt::RoundCap));
    for (int x=int(std::floor(area.x()/d))*d; x<=area.right(); x+=d)
        for (int y=int(std::floor(area.y()/d))*d; y<=area.bottom(); y+=d) p->drawPoint(x,y);
}
void WorkflowCanvas::updateFocus() {
    const auto selected=scene()->selectedItems();
    const auto key=selected.isEmpty() ? QString() : selected.first()->data(0).toString();
    for (auto *item:scene()->items()) {
        if (auto *edge=dynamic_cast<Wire *>(item)) {
            const bool active=edge->data(2)==key || edge->data(3)==key;
            if (edge->active!=active) { edge->active=active; edge->update(); }
        }
    }
}
void WorkflowCanvas::select(const QString &key,bool reveal) {
    QScopedValueRollback<bool> lock(drawing_,true);
    scene()->clearSelection();
    for (auto *item : scene()->items()) {
        if (item->data(0)!=key || !(item->flags() & QGraphicsItem::ItemIsSelectable)) continue;
        item->setSelected(true);
        if (reveal) ensureVisible(item,18,18);
        break;
    }
    updateFocus();
}
void WorkflowCanvas::draw(const QJsonObject &definition,const QJsonObject &plan,const QString &selected,bool refit) {
    QScopedValueRollback<bool> lock(drawing_,true);
    cancelLink(); scene()->clear();
    QHash<QString,QJsonArray> exits;
    const auto edges=definition.value("edges").toArray();
    for (const auto &v:edges) exits[v.toObject().value("from").toString()].append(v);
    QHash<QString,QJsonObject> agents;
    for (const auto &v:plan.value("agents").toArray()) agents.insert(v.toObject().value("id").toString(),v.toObject());
    QHash<QString,Card *> cards;
    for (const auto &v:definition.value("nodes").toArray()) {
        const auto node=v.toObject();
        const auto id=node.value("id").toString();
        auto *card=new Card(node,exits.value(id),agents.value(id));
        cards.insert(id,card); scene()->addItem(card);
        card->moved=[this,id,card]{
            if (drawing_) return;
            automatic_=false;
            updatePaths();
            if (onMove) onMove(id,card->pos());
        };
    }
    for (const auto &v:edges) {
        const auto e=v.toObject();
        auto *from=cards.value(e.value("from").toString());
        auto *to=cards.value(e.value("to").toString());
        if (!from || !to || !to->input) continue;
        auto *out=from->outputs.value(e.value("port").toString("next"));
        if (out) scene()->addItem(new Wire(out,to->input,e));
    }
    if (refit || automatic_) fit();
    select(selected);
}
void WorkflowCanvas::updatePaths() {
    for (auto *item : scene()->items()) if (auto *edge=dynamic_cast<Wire *>(item)) edge->position();
}
bool WorkflowCanvas::interacting() const { return drag_ || scene()->mouseGrabberItem(); }
void WorkflowCanvas::zoom(qreal factor) {
    automatic_=false;
    const qreal scaleNow=transform().m11();
    const qreal relative=qBound(0.12,scaleNow*factor,3.0)/scaleNow;
    scale(relative,relative);
}
void WorkflowCanvas::fit() {
    if (scene()->items().isEmpty()) return;
    automatic_=true;
    const auto bounds=scene()->itemsBoundingRect().adjusted(-22,-26,22,26);
    const qreal factor=qBound(0.12,qMin(viewport()->width()/bounds.width(),viewport()->height()/bounds.height()),1.18);
    setTransform(QTransform::fromScale(factor,factor)); centerOn(bounds.center());
}
void WorkflowCanvas::resizeEvent(QResizeEvent *e) {
    QGraphicsView::resizeEvent(e);
    if (automatic_) fit();
}
void WorkflowCanvas::wheelEvent(QWheelEvent *e) {
    if (!e->angleDelta().y()) { QGraphicsView::wheelEvent(e); return; }
    zoom(e->angleDelta().y()>0 ? 1.12 : 1/1.12);
    e->accept();
}
void WorkflowCanvas::mousePressEvent(QMouseEvent *e) {
    auto *item=itemAt(e->pos());
    if (e->button()==Qt::LeftButton && item && item->data(1)=="output") {
        setFocus(); from_=item->data(0).toString(); port_=item->data(2).toString();
        origin_=item->scenePos();
        drag_=scene()->addPath(QPainterPath(origin_),QPen(colors().blue,2.5,Qt::DashLine));
        drag_->setZValue(-0.5); e->accept(); return;
    }
    if (!item) automatic_=false;
    QGraphicsView::mousePressEvent(e);
}
void WorkflowCanvas::mouseMoveEvent(QMouseEvent *e) {
    if (!drag_) { QGraphicsView::mouseMoveEvent(e); return; }
    const auto cursor=mapToScene(e->pos());
    auto *target=cardFor(itemAt(e->pos()));
    if (target && (!target->input || target->data(0)==from_)) target=nullptr;
    for (auto *item:scene()->items()) {
        if (auto *card=dynamic_cast<Card *>(item); card && card->target!=(card==target)) {
            card->target=(card==target); card->update();
        }
    }
    const auto endpoint=target ? target->input->scenePos() : cursor;
    drag_->setPath(pathFor(origin_,endpoint,qMin(origin_.y(),endpoint.y())-64));
    ensureVisible(QRectF(cursor,QSizeF(1,1)),20,20); e->accept();
}
void WorkflowCanvas::cancelLink() {
    if (!drag_) return;
    delete drag_; drag_=nullptr;
    for (auto *item:scene()->items()) if (auto *card=dynamic_cast<Card *>(item);card && card->target) {
        card->target=false; card->update();
    }
}
void WorkflowCanvas::mouseReleaseEvent(QMouseEvent *e) {
    if (!drag_) { QGraphicsView::mouseReleaseEvent(e); return; }
    cancelLink(); e->accept();
    auto *card=cardFor(itemAt(e->pos()));
    if (card && card->input && card->data(0)!=from_) {
        if (onConnect) onConnect(from_,port_,card->data(0).toString());
    } else if (onHint) onHint("从右侧端口拖到另一个节点上才能连接，原有连线已保留。");
}
void WorkflowCanvas::keyPressEvent(QKeyEvent *e) {
    if (e->key()==Qt::Key_Escape && drag_) { cancelLink(); e->accept(); return; }
    if (e->key()==Qt::Key_Delete && !interacting()) {
        if (!scene()->selectedItems().isEmpty() && onDelete) onDelete();
        e->accept(); return;
    }
    QGraphicsView::keyPressEvent(e);
}
