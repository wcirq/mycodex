#pragma once

#include "backend_client.hpp"

#include <QDialog>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QGraphicsPathItem;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class NodeCard;
class FlowStepCard;

// A desktop-only view. All definitions and traces are read and written through
// the headless backend; this class never accesses the SQLite database or workspace.
class WorkflowEditor final : public QDialog {
public:
    WorkflowEditor(BackendClient &backend, QString projectId, QString sessionId,
                   QString preferredTurnId = {}, QWidget *parent = nullptr);
    ~WorkflowEditor() override;
    void applyTheme(bool dark);
protected:
    void closeEvent(QCloseEvent *event) override;

private:
    QJsonValue call(const QString &method, const QJsonObject &params = {});
    void loadProjectDefinition();
    void loadProviders();
    void loadTurns(const QString &preferredTurnId);
    void selectRun();
    void fetchTrace(bool reset);
    void consumeTraceEvent(const QJsonObject &event);
    void renderCanvas();
    void renderAgentCanvas();
    void openAgentFlow(const QString &agentId);
    void returnToWorkflow();
    void renderInnerInspector();
    QJsonObject modelCallDetail(const QString &itemId);
    void renderModelCallInspector(const QString &itemId);
    void showModelCallDialog();
    void useThreeAgentTemplate();
    void redrawEdges();
    void renderInspector();
    void renderTraceItems();
    void updateControls();
    void setSelectedNode(const QString &id);
    void updateNode(const QString &id, const QString &key, const QJsonValue &value);
    void markDirty();
    void saveDefinition();
    void addAgent();
    void removeAgent();
    void moveAgent(int direction);
    void chooseCapabilities();
    void useTraceAsDraft();
    QVector<QJsonObject> orderedNodes(const QJsonObject &definition) const;
    void replaceOrderedNodes(const QVector<QJsonObject> &nodes);
    QJsonObject nodeById(const QString &id) const;
    QString selectedTurnId() const;
    bool confirmDiscard();

    BackendClient &backend_;
    QString projectId_;
    QString sessionId_;
    QString modeTurnId_;
    QString selectedNodeId_;
    QJsonObject projectDefinition_;
    QJsonObject definition_;
    QJsonObject traceDefinition_;
    QHash<QString, QJsonObject> agentStates_;
    QHash<QString, QStringList> agentItemOrder_;
    QHash<QString, QStringList> agentFlowOrder_;
    QHash<QString, QJsonObject> itemStates_;
    QHash<QString, QString> itemTexts_;
    QHash<QString, QJsonObject> modelCallDetails_;
    QHash<QString, QJsonObject> gateStates_;
    QHash<QString, NodeCard *> cards_;
    QHash<QString, FlowStepCard *> innerCards_;
    QVector<QGraphicsPathItem *> edgeItems_;
    QString drilledAgentId_;
    QString selectedInnerStepId_;
    QJsonArray turns_;
    qint64 eventCursor_ = 0;
    bool dirty_ = false;
    bool updatingInspector_ = false;
    bool loadingTrace_ = false;
    bool renderingCanvas_ = false;
    bool hasSnapshot_ = false;
    bool themeDark_ = true;
    QGraphicsScene *scene_ = nullptr;
    QGraphicsView *view_ = nullptr;
    QComboBox *runCombo_ = nullptr;
    QLabel *modeLabel_ = nullptr;
    QLabel *flowBreadcrumb_ = nullptr;
    QLabel *nodeTypeLabel_ = nullptr;
    QWidget *configPanel_ = nullptr;
    QLabel *editHelp_ = nullptr;
    QLabel *traceHeading_ = nullptr;
    QLabel *traceStatusLabel_ = nullptr;
    QLineEdit *nameEdit_ = nullptr;
    QComboBox *providerCombo_ = nullptr;
    QPlainTextEdit *promptEdit_ = nullptr;
    QCheckBox *toolsCheck_ = nullptr;
    QCheckBox *enabledCheck_ = nullptr;
    QPushButton *capabilitiesButton_ = nullptr;
    QTreeWidget *steps_ = nullptr;
    QPlainTextEdit *detail_ = nullptr;
    QPushButton *fullModelCallButton_ = nullptr;
    QPushButton *addButton_ = nullptr;
    QPushButton *removeButton_ = nullptr;
    QPushButton *upButton_ = nullptr;
    QPushButton *downButton_ = nullptr;
    QPushButton *saveButton_ = nullptr;
    QPushButton *draftButton_ = nullptr;
    QPushButton *templateButton_ = nullptr;
    QPushButton *openAgentFlowButton_ = nullptr;
    QPushButton *backToWorkflowButton_ = nullptr;
    QTimer *pollTimer_ = nullptr;
};
