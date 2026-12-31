#pragma once

#include <workbench/types.hpp>

#include <QSqlDatabase>
#include <QByteArray>
#include <QVector>

namespace wb {

struct TurnRecord {
    QString id;
    QString sessionId;
    QString prompt;
    QString status;
    QString startedAt;
    QString finishedAt;
    QString reason;
};

struct StoredEvent {
    qint64 id = 0;
    QString turnId;
    QString sessionId;
    QString type;
    QJsonObject data;
    QString createdAt;
};

class Store final {
public:
    Store() = default;
    ~Store();
    bool open(const QString &dataDirectory, bool initializeSchema = true);
    QString lastError() const { return error_; }
    QVector<Project> projects() const;
    Project project(const QString &id) const;
    QString addProject(const QString &path, const QString &name);
    bool updateProject(const QString &projectId, const QString &name, const QString &path);
    bool deleteProject(const QString &projectId);
    bool setProjectPrompt(const QString &projectId, const QString &prompt);
    QJsonObject workflow(const QString &projectId) const;
    QJsonObject saveWorkflow(const QString &projectId, const QJsonObject &definition, int expectedRevision);
    QJsonObject globalWorkflow() const;
    QJsonObject saveGlobalWorkflow(const QJsonObject &definition, int expectedRevision);
    QJsonObject generalFlowRules() const;
    QJsonObject saveGeneralFlowRules(const QJsonObject &rules, int expectedRevision);
    QJsonObject capabilityConfig() const;
    QJsonObject saveCapabilityConfig(const QJsonObject &config, int expectedRevision);
    QVector<Session> sessions(const QString &projectId) const;
    Session session(const QString &id) const;
    QString addSession(const QString &projectId, const QString &title, const QString &providerId);
    bool renameSession(const QString &sessionId, const QString &title);
    bool sessionAutoApprove(const QString &sessionId) const;
    bool sessionFullAutoApprove(const QString &sessionId) const;
    bool setSessionFullAutoApprove(const QString &sessionId, bool enabled);
    bool setSessionAutoApprove(const QString &sessionId, bool enabled);
    bool hasSessionCommandGrant(const QString &sessionId, const QString &toolName,
                                const QString &shell, const QString &command,
                                const QString &projectRoot) const;
    bool addSessionCommandGrant(const QString &sessionId, const QString &toolName,
                                const QString &shell, const QString &command,
                                const QString &projectRoot);
    bool removeSessionCommandGrant(const QString &sessionId, const QString &toolName,
                                   const QString &shell, const QString &command,
                                   const QString &projectRoot);
    bool deleteSession(const QString &sessionId);
    QString branchSession(const QString &sessionId, const QString &title = {}, qint64 throughMessageId = 0);
    QVector<Message> messages(const QString &sessionId) const;
    qint64 appendMessage(const QString &sessionId, const QString &role, const QString &content, const QJsonObject &meta);
    bool publishWorkflowAnswer(const QString &sessionId, qint64 id);
    QString beginTurn(const QString &sessionId, const QString &prompt);
    bool finishTurn(const QString &turnId, const QString &status, const QString &reason);
    QVector<TurnRecord> turns(const QString &sessionId) const;
    qint64 appendEvent(const QString &turnId, const QString &type, const QJsonObject &data);
    QVector<StoredEvent> events(const QString &sessionId, qint64 afterId = 0, int limit = 500,
                                const QString &turnId = {}) const;
    bool saveModelCallDetail(const QString &itemId, const QString &turnId,
                             const QJsonObject &detail, const QByteArray &requestBody);
    QJsonObject modelCallDetail(const QString &itemId, int bodyOffset = 0,
                                int bodyLimit = 200000) const;
    Usage usage(const QString &sessionId) const;
    bool addUsage(const QString &sessionId, const QString &model, qint64 input, qint64 output, bool complete);
    QVector<Provider> providers() const;
    Provider provider(const QString &id) const;
    QString saveProvider(Provider value);
    bool setProviderEnabled(const QString &id, bool enabled);
    bool deleteProvider(const QString &id);
    QJsonObject importAttachment(const QString &sessionId, const QString &fileName,
                                 const QByteArray &bytes, const QString &mime);
    QJsonObject attachment(const QString &sessionId, const QString &attachmentId) const;
    QByteArray attachmentBytes(const QString &sessionId, const QString &attachmentId) const;
    QString globalPrompt() const;
    bool setGlobalPrompt(const QString &prompt);
    QString basePrompt() const;
    bool setBasePrompt(const QString &prompt);
    int modelCallCheckpoint() const;
    bool setModelCallCheckpoint(int value);
    QVector<Schedule> schedules(const QString &projectId = {}) const;
    Schedule schedule(const QString &id) const;
    QString addSchedule(const Schedule &value);
    bool setScheduleEnabled(const QString &id, bool enabled);
    QString beginScheduleRun(const QString &id, bool force);
    bool attachRunSession(const QString &runId, const QString &sessionId);
    void finishScheduleRun(const QString &runId, const QString &status);
private:
    QJsonObject withWorkflowRules(QJsonObject definition) const;
    QJsonObject writeGeneralFlowRules(const QJsonObject &rules, int expectedRevision);
    bool createSchema();
    bool execSql(const QString &sql) const;
    mutable QString error_;
    QSqlDatabase db_;
    QString dataDirectory_;
};

} // namespace wb
