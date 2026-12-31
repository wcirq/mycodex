#pragma once

#include <QGraphicsView>
#include <QJsonObject>
#include <functional>

// The canvas manipulates geometry and endpoints. Only the backend decides which
// paths are executable and which tools each agent can use.
class WorkflowCanvas final : public QGraphicsView {
public:
    explicit WorkflowCanvas(QWidget *parent);
    void draw(const QJsonObject &definition, const QJsonObject &plan,
              const QString &selected, bool refit = false);
    void select(const QString &key, bool reveal = false);
    void fit();
    void zoom(qreal factor);
    bool interacting() const;
    std::function<void(QString)> onSelect;
    std::function<void(QString,QPointF)> onMove;
    std::function<void(QString,QString,QString)> onConnect;
    std::function<void()> onDelete;
    std::function<void(QString)> onHint;
protected:
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void drawBackground(QPainter *painter, const QRectF &rect) override;
private:
    void updatePaths();
    void cancelLink();
    void updateFocus();
    bool automatic_ = true, drawing_ = false;
    QGraphicsPathItem *drag_ = nullptr;
    QString from_, port_, marked_;
    QPointF origin_;
};
