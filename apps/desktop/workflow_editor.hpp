#pragma once

#include "backend_client.hpp"

#include <QDialog>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>

class QComboBox;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class QTreeWidget;
class FlowStepCard;

// Read-only projection of one recorded turn. Never consult current workflow
// settings or the live resource catalog to fill gaps in a historical trace.
class WorkflowEditor final : public QDialog {
public:
    WorkflowEditor(BackendClient &backend, QString projectId, QString sessionId,
                   QString preferredTurnId = {}, QWidget *parent = nullptr);
    ~WorkflowEditor() override;
    void applyTheme(bool dark);

private:
    struct Step {
        QString id;
        QString kind;
        QString title;
        QString caption;
        QString status;
    };
    QJsonValue call(const QString &method, const QJsonObject &params = {});
    void loadTurns(const QString &preferredTurnId);
    void selectRun();
    void fetchTrace(bool reset);
    void consumeTraceEvent(const QJsonObject &event);
    void openAgentFlow(const QString &agentId);
    void renderCanvas(bool resetView);
    void renderInspector();
    void fitCanvas();
    QVector<Step> overview() const;
    QVector<Step> agentSteps(const QString &agentId) const;
    QJsonObject currentTurn() const;
    QJsonObject nodeById(const QString &id) const;
    QString visitTitle(const QString &id) const;
    QString transitionLabel(const QString &id) const;
    QString transitionDetails(const QString &id) const;
    QString answerVisit() const;
    QString toolTitle(const QJsonObject &item) const;
    QString agentOutput(const QString &id) const;
    QString routeDetails() const;
    QString stepDetails(const QString &id) const;
    QJsonObject modelCallDetail(const QString &itemId);
    void renderModelCallInspector(const QString &itemId);
    void showModelCallDialog();

    BackendClient &backend_;
    QString sessionId_;
    QString modeTurnId_;
    QString selectedNodeId_;
    QString drilledAgentId_;
    QString selectedInnerStepId_;
    QJsonArray turns_;
    QJsonObject traceDefinition_;
    QJsonObject route_;
    QJsonObject workflowSnapshot_;
    QJsonObject rules_;
    QHash<QString, QJsonObject> sources_;
    QStringList agentOrder_;
    QHash<QString, QJsonObject> agentStates_;
    QHash<QString, QJsonObject> transitions_;
    QHash<QString, QStringList> agentFlowOrder_;
    QHash<QString, QJsonObject> itemStates_;
    QHash<QString, QString> itemTexts_;
    QHash<QString, QJsonObject> modelCallDetails_;
    QHash<QString, QJsonObject> gateStates_;
    QHash<QString, QJsonObject> decisions_;
    QHash<QString, QString> currentItems_;
    QHash<QString, QString> currentGates_;
    QHash<QString, FlowStepCard *> cards_;
    qint64 eventCursor_ = 0;
    bool loadingTrace_ = false;
    bool renderingCanvas_ = false;
    bool themeDark_ = true;
    QGraphicsScene *scene_ = nullptr;
    QGraphicsView *view_ = nullptr;
    QComboBox *runCombo_ = nullptr;
    QLabel *modeLabel_ = nullptr;
    QLabel *flowBreadcrumb_ = nullptr;
    QLabel *nodeTypeLabel_ = nullptr;
    QLabel *traceStatusLabel_ = nullptr;
    QTreeWidget *steps_ = nullptr;
    QPlainTextEdit *detail_ = nullptr;
    QPushButton *fullModelCallButton_ = nullptr;
    QPushButton *openAgentFlowButton_ = nullptr;
    QPushButton *backToWorkflowButton_ = nullptr;
    QTimer *pollTimer_ = nullptr;
};
