#pragma once

#include <workbench/store.hpp>
#include <workbench/workflow_run.hpp>
#include <workbench/types.hpp>
#include <QJsonArray>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringConverter>
#include <QVector>
#include <QElapsedTimer>
#include <QSet>

#include <memory>
#include <functional>

namespace wb {

class ModelStream;
struct ModelResponse;
class FileWriteCoordinator;

class Workbench final : public QObject {
    Q_OBJECT
public:
    explicit Workbench(QObject *parent = nullptr);
    ~Workbench() override;

    bool open(const QString &dataDirectory = {}, bool initializeSchema = true);
    QString lastError() const { return error_; }

    QVector<Project> projects() const;
    Project project(const QString &id) const;
    QString addProject(const QString &path, const QString &name = {});
    bool updateProject(const QString &projectId, const QString &name = {}, const QString &path = {});
    bool renameProject(const QString &projectId, const QString &name);
    bool deleteProject(const QString &projectId);
    bool setProjectPrompt(const QString &projectId, const QString &prompt);
    QJsonObject workflow(const QString &projectId) const;
    QJsonObject saveWorkflow(const QString &projectId, const QJsonObject &definition, int expectedRevision);
    QJsonObject globalWorkflow() const;
    QString testWorkflowDecision(const QJsonObject &params);
    QJsonObject previewWorkflow(const QString &prompt, const QString &trigger = QStringLiteral("chat"),
                                const QString &projectId = {}, const QJsonObject &draft = {},
                                const QString &inspectRouteId = {}) const;
    QJsonObject executionFlow(const QString &projectId = {}) const;
    QJsonObject saveGlobalWorkflow(const QJsonObject &definition, int expectedRevision);
    QJsonObject generalFlowRules() const;
    QJsonObject saveGeneralFlowRules(const QJsonObject &rules, int expectedRevision);
    QJsonObject capabilityConfig() const;
    QJsonObject saveCapabilityConfig(const QJsonObject &config, int expectedRevision);

    QVector<Session> sessions(const QString &projectId) const;
    Session session(const QString &id) const;
    QString addSession(const QString &projectId, const QString &title, const QString &providerId = {});
    bool renameSession(const QString &sessionId, const QString &title);
    bool deleteSession(const QString &sessionId);
    QString branchSession(const QString &sessionId, const QString &title = {}, qint64 throughMessageId = 0);
    QVector<Message> messages(const QString &sessionId) const;
    QVector<TurnRecord> turns(const QString &sessionId) const;
    QVector<StoredEvent> events(const QString &sessionId, qint64 afterId = 0, int limit = 500,
                                const QString &turnId = {}) const;
    QJsonObject modelCallDetail(const QString &itemId, int bodyOffset = 0,
                                int bodyLimit = 200000) const;
    Usage usage(const QString &sessionId) const;

    QVector<Provider> providers() const;
    Provider provider(const QString &id) const;
    QString saveProvider(Provider value);
    bool setProviderEnabled(const QString &id, bool enabled);
    bool deleteProvider(const QString &id);
    QJsonObject importAttachment(const QString &sessionId, const QString &fileName,
                                 const QByteArray &bytes, const QString &mime);
    // Attach an idle worker to the owning backend's in-memory credentials.
    void shareTemporaryKeysFrom(const Workbench &owner) { temporaryKeys_ = owner.temporaryKeys_; }
    void setTemporaryKey(const QString &providerId, const QString &key);
    bool setProviderKey(const QString &providerId, const QString &key, bool persist);
    bool clearProviderKey(const QString &providerId);
    QString keySource(const QString &providerId) const;
    bool testProvider(const QString &providerId);
    QString globalPrompt() const;
    bool setGlobalPrompt(const QString &prompt);
    QString basePrompt() const;
    QString defaultBasePrompt() const;
    bool setBasePrompt(const QString &prompt);
    QString effectivePrompt(const QString &projectId) const;
    QString previewPrompt(const QString &projectId, const QString &base, const QString &global, const QString &projectRules) const;
    QVector<Schedule> schedules(const QString &projectId = {}) const;
    QString addSchedule(const Schedule &value);
    bool setScheduleEnabled(const QString &id, bool enabled);
    QString startSchedule(const QString &id, bool force = false, bool unattended = false);

    bool start(const QString &sessionId, const QString &prompt, const QString &providerId = {},
               bool autoApprove = false, const QJsonArray &attachmentIds = {});
    void setFileWriteCoordinator(FileWriteCoordinator *coordinator);
    void setBackgroundJobStarter(std::function<QString(const BackgroundJobRequest &, QString *)> starter);
    bool approve(bool accepted);
    bool approveForTurn();
    bool approveForSession();
    bool sessionAutoApprove(const QString &sessionId) const;
    bool sessionFullAutoApprove(const QString &sessionId) const;
    bool setSessionFullAutoApprove(const QString &sessionId, bool enabled);
    bool approveForSessionAll();
    bool setSessionAutoApprove(const QString &sessionId, bool enabled);
    bool answerQuestion(const QJsonObject &answers);
    bool steer(const QString &sessionId, const QString &text, const QJsonArray &attachmentIds = {});
    int modelCallCheckpoint() const;
    bool setModelCallCheckpoint(int value);
    int modelCallsUsed() const { return busy_ ? steps_ : 0; }
    int modelCallBudget() const { return busy_ ? modelCallBudget_ : 0; }
    bool continueModelCalls(int additional = 20);
    void cancel();
    bool busy() const { return busy_; }
    bool autoApproveTurn() const { return busy_ && autoApproveTurn_; }
    QString activeSessionId() const { return activeSessionId_; }
    QString activeTurnId() const { return activeTurnId_; }
    QJsonObject activeRoute() const { return activeRoute_; }
    Provider activeProvider() const { return activeProvider_; }
    QString activeWorkspaceRoot() const { return busy_ ? activeProjectPath_ : QString(); }
    QString activeAgentName() const {
        return activeAgentIndex_ >= 0 && activeAgentIndex_ < activeAgents_.size()
            ? activeAgents_[activeAgentIndex_].value("name").toString() : QString();
    }
    bool hasPending() const { return pending_.name.size() > 0; }
    Pending pending() const { return pending_; }

    // Useful for both the desktop UI and deterministic CLI tests.
    QString listFiles(const QString &projectId) const;
    QString readFile(const QString &projectId, const QString &relativePath) const;

signals:
    void changed();
    void statusChanged(const QString &status);
    void approvalRequired();
    void turnFinished(bool success, const QString &reason);
    void providerTestFinished(const QString &providerId, bool success, const QString &message);
    void outputDelta(const QString &sessionId, const QString &text);
    void toolOutputDelta(const QString &sessionId, const QString &text);
    void turnStarted(const QString &sessionId, const QString &turnId);
    void workflowRoute(const QString &sessionId,const QString &turnId,const QJsonObject &route);
    void workflowDecisionTest(const QJsonObject &result);
    void turnCompleted(const QString &sessionId, const QString &turnId, const QString &status, const QString &reason);
    void itemStarted(const QString &sessionId, const QString &turnId, const QString &itemId,
                     const QString &type, const QJsonObject &data);
    void itemDelta(const QString &sessionId, const QString &turnId, const QString &itemId,
                   const QString &type, const QString &delta);
    void itemCompleted(const QString &sessionId, const QString &turnId, const QString &itemId,
                       const QString &type, const QJsonObject &data);

private:
    void sendRequest();
    void handleResponse(const ModelResponse &response);
    void processTools();
    void completeTool(const ToolCall &call, const QString &result, const QJsonObject &extra = {});
    void flushProcessOutput();
    void terminateProcessTree();
    void beginItem(const QString &itemId, const QString &type, const QJsonObject &data);
    void appendItemDelta(const QString &itemId, const QString &type, const QString &delta);
    void endItem(const QString &itemId, const QString &type, const QJsonObject &data);
    void recordGate(const QString &phase, const Pending &proposal, const QString &status,
                    const QString &scope);
    bool activateAgent(int index);
    bool prepareVisit(QString nodeId);
    void runVisit();
    void followEdge(const QJsonObject &choice, bool forced=false);
    void handleDecision(const ModelResponse &response);
    bool isDecision() const;
    QString promptForAgent(int index) const;
    void completeActiveAgent(const QString &status, const QString &output = {}, const QString &reason = {});
    void finish(bool success, const QString &reason, const QString &status = {});
    void releaseFileReservation();
    void releaseCommandReservation();
    QString executeReadTool(const ToolCall &call) const;
    void executeConfiguredSource(const ToolCall &call, const QJsonObject &source);
    QString keyForProvider(const Provider &provider) const;
    QString currentKey() const;

    mutable QString error_;
    Store store_;
    QNetworkAccessManager network_;
    QProcess *process_ = nullptr;
#ifdef Q_OS_WIN
    void *processJob_ = nullptr;
#endif
    QNetworkReply *reply_ = nullptr;
    QNetworkReply *sourceReply_ = nullptr;
    QProcess *sourceProcess_ = nullptr;
    ToolCall activeSourceCall_;
    QNetworkReply *probeReply_ = nullptr;
    std::unique_ptr<ModelStream> stream_;
    QString dataDirectory_;
    QString activeSessionId_;
    QString activeTurnId_;
    QString activeTurnPrompt_;
    QString activeAssistantItemId_;
    QString activeCommandItemId_;
    QString activeProjectPath_;
    QString baseSystemPrompt_;
    QString activeSystemPrompt_;
    Provider activeProvider_;
    QJsonObject activeWorkflow_;
    WorkflowRun run_;
    QJsonObject plan_;
    QHash<QString,Provider> frozenProviders_;
    QJsonArray initialSkips_;
    QSet<QString> requiredModalities_;
    QString previousAgentName_;
    qint64 candidateAnswer_ = 0;
    int pendingDecisionTests_ = 0;
    QJsonObject activeRoute_;
    QJsonObject activeCapabilityConfig_;
    QJsonArray activeExtraTools_;
    QVector<QJsonObject> activeAgents_;
    QVector<Provider> activeAgentProviders_;
    int activeAgentIndex_ = -1;
    bool activeAgentStarted_ = false;
    bool activeAgentTools_ = true;
    int activeAgentHandoffIndex_ = -1;
    QString activeAgentHandoffText_;
    QString previousAgentOutput_;
    QString activeAgentStartedAt_;
    QElapsedTimer activeAgentTimer_;
    QElapsedTimer activeRequestTimer_;
    qint64 activeAgentInputTokens_ = 0;
    qint64 activeAgentOutputTokens_ = 0;
    bool activeAgentUsageKnown_ = true;
    using TemporaryKeys = QHash<QString, QString>;
    std::shared_ptr<TemporaryKeys> temporaryKeys_ = std::make_shared<TemporaryKeys>();
    QVector<ToolCall> remainingTools_;
    Pending pending_;
    QByteArray pendingHash_;
    QByteArray processOutput_;
    QByteArray processPendingOutput_;
    QString processOutputText_;
    QStringList queuedSteer_;
    QVector<QJsonArray> queuedSteerAttachments_;
    bool processOutputTruncated_ = false;
    bool processBinaryOutput_ = false;
    bool processTimedOut_ = false;
    QString assistantEmittedText_;
    bool busy_ = false;
    bool activeRouteRecorded_ = false;
    int steps_ = 0;
    int modelCallBudget_ = 40;
    QString activeScheduleRunId_;
    QString activeScheduleSourceId_;
    bool unattended_ = false;
    bool autoApproveTurn_ = false;
    QSet<QString> turnCommandGrants_;
    FileWriteCoordinator *fileWriteCoordinator_ = nullptr;
    std::function<QString(const BackgroundJobRequest &, QString *)> backgroundJobStarter_;
    QString reservedFilePath_;
    QString reservedFileItemId_;
    QString reservedCommandProject_;
    QString reservedCommandItemId_;
    QString waitingConflictPath_;
    QString conflictApprovedItemId_;
    QString retryToolItemId_;
};

} // namespace wb
