#pragma once

#include <QGraphicsView>
#include <QJsonObject>
#include <functional>

// Draws the chosen branch and the selected agent's possible actions.
// Only the backend resolves branch membership and tool availability.
class WorkflowCanvas final : public QGraphicsView {
public:
    explicit WorkflowCanvas(QWidget *parent);
    void draw(const QJsonObject &definition, const QJsonObject &plan,
              const QString &agent, const QString &selected, bool preview);
    void fit();
    std::function<void(QString)> onSelect;
protected:
    void resizeEvent(QResizeEvent *event) override;
private:
    bool automatic_ = true;
    bool drawing_ = false;
    QString focusId_;
public:
    void zoom(qreal factor);
};
