#pragma once

#include <QDialog>
#include <QHash>
#include <QJsonObject>

class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPlainTextEdit;
class BackendClient;

// Product-wide execution map. It describes possible branches, not a turn trace.
class GeneralFlowDialog final : public QDialog {
    Q_OBJECT
public:
    explicit GeneralFlowDialog(BackendClient &backend, QWidget *parent = nullptr, bool embedded = false);
signals:
    void editAgentChainRequested();
private:
    void draw(bool dark);
    QGraphicsScene *scene_ = nullptr;
    QGraphicsView *view_ = nullptr;
    QLabel *detail_ = nullptr;
    QPlainTextEdit *ruleEdit_ = nullptr;
    QHash<QString, QString> descriptions_;
    BackendClient &backend_;
    QJsonObject definition_;
    QJsonObject rules_;
    int revision_ = 0;
    QString selectedNodeId_;
};
