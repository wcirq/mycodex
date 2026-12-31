#include "rpc_service.hpp"

#include <workbench/runtime_layout.hpp>
#include <workbench/model_catalog.hpp>
#include <workbench/workflow.hpp>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QTimer>
#include <limits>

namespace {
QJsonObject projectJson(const wb::Project &p) { return {{"id", p.id}, {"name", p.name}, {"path", p.path}, {"prompt", p.prompt}}; }
QJsonObject sessionJson(const wb::Session &s) { return {{"id", s.id}, {"projectId", s.projectId}, {"title", s.title}, {"providerId", s.providerId}, {"createdAt", s.createdAt}}; }
QJsonObject providerJson(const wb::Provider &p) { return {{"id", p.id}, {"name", p.name}, {"kind", p.kind}, {"url", p.url}, {"model", p.model}, {"keyEnv", p.keyEnv}, {"platformId", p.platformId}, {"credentialRef", p.credentialRef}, {"modalities", QJsonArray::fromStringList(p.modalities)}, {"enabled", p.enabled}}; }
QJsonObject messageJson(const wb::Message &m) { return {{"id", m.id}, {"role", m.role}, {"content", m.content}, {"meta", m.meta}, {"createdAt", m.createdAt}}; }
QJsonObject scheduleJson(const wb::Schedule &s) { return {{"id", s.id}, {"projectId", s.projectId}, {"sourceSessionId", s.sourceSessionId}, {"name", s.name}, {"prompt", s.prompt}, {"providerId", s.providerId}, {"intervalMinutes", s.intervalMinutes}, {"nextAt", s.nextAt}, {"enabled", s.enabled}}; }
QJsonObject turnJson(const wb::TurnRecord &t) { return {{"id", t.id}, {"sessionId", t.sessionId}, {"prompt", t.prompt}, {"status", t.status}, {"startedAt", t.startedAt}, {"finishedAt", t.finishedAt}, {"reason", t.reason}}; }
QJsonObject storedEventJson(const wb::StoredEvent &e) { return {{"id", e.id}, {"turnId", e.turnId}, {"sessionId", e.sessionId}, {"type", e.type}, {"data", e.data}, {"createdAt", e.createdAt}}; }
QJsonObject pendingJson(const wb::Pending &p, const wb::Workbench &workbench) {
    QJsonObject value{{"name", p.name}, {"target", p.target}, {"oldContent", p.oldContent},
                      {"newContent", p.newContent}, {"command", p.command}, {"shell", p.shell},
                      {"timeoutMs", p.timeoutMs}, {"title", p.title}, {"isNewFile", p.isNewFile}, {"itemId", p.itemId},
                      {"options", QJsonArray::fromStringList(p.options)},
                      {"conflictingSessionId", p.conflictingSessionId},
                      {"conflictingTurnId", p.conflictingTurnId},
                      {"conflictingItemId", p.conflictingItemId},
                      {"approvalCategory", p.approvalCategory},
                      {"riskReason", p.riskReason},
                      {"approvalScopeHint", p.approvalScopeHint},
                      {"requiresExplicitApproval", p.requiresExplicitApproval},
                      {"confirmationStep", p.confirmationStep},
                      {"confirmationTotal", p.confirmationTotal}};
    if (p.name == "model_budget") {
        value.insert("modelCallsUsed", workbench.modelCallsUsed());
        value.insert("modelCallBudget", workbench.modelCallBudget());
    }
    if (!p.name.isEmpty()) {
        value.insert("agentName", workbench.activeAgentName());
        const auto session = workbench.session(workbench.activeSessionId());
        const auto project = workbench.project(session.projectId);
        value.insert("workspaceRoot", project.path);
        if ((p.name == "write_file" || p.name == "apply_patch" || p.name == "file_conflict") && !project.path.isEmpty())
            value.insert("absoluteTarget", QDir(project.path).absoluteFilePath(p.target));
    }
    return value;
}
}

RpcService::RpcService(wb::Workbench &workbench, const QString &dataDirectory, QObject *parent)
    : QObject(parent), workbench_(workbench), dataDirectory_(dataDirectory),
      jobs_(wb::RuntimeLayout(dataDirectory).path(wb::RuntimeLayout::Area::Jobs), this) {
    connect(&workbench_, &wb::Workbench::changed, this, [this]() { event("changed"); });
    connect(&workbench_, &wb::Workbench::workflowDecisionTest,this,[this](const QJsonObject &result){
        event("workflowDecisionTest",result);
    });
    connect(&workbench_, &wb::Workbench::providerTestFinished, this, [this](const QString &id, bool success, const QString &message) {
        event("providerTest", {{"providerId", id}, {"success", success}, {"message", message}});
    });
    connect(&jobs_, &BackgroundJobManager::changed, this, [this](const QJsonObject &job) {
        event("jobUpdated", job);
    });
    connect(&jobs_, &BackgroundJobManager::finished, this, [this](const QJsonObject &job) {
        const QString id = job.value("jobId").toString();
        const JobLease lease = jobLeases_.take(id);
        if (!lease.projectPath.isEmpty()) writeCoordinator_.releaseCommand(lease.projectPath, lease.owner);
        event("jobFinished", job);
    });
}

RpcService::~RpcService() {
    // The job manager terminates live child processes while its member
    // destructor runs. By then RpcServer's transport members may be gone.
    disconnect(&jobs_, nullptr, this, nullptr);
}

wb::Workbench *RpcService::createWorker(QString &error) {
    int activeCount = 0;
    for (wb::Workbench *worker : workers_) if (worker->busy()) ++activeCount;
    if (activeCount >= 8) { error = QStringLiteral("当前最多同时运行 8 个任务"); return nullptr; }
    auto *worker = new wb::Workbench(this);
    if (!worker->open(dataDirectory_, false)) {
        error = worker->lastError();
        worker->deleteLater();
        return nullptr;
    }
    worker->setFileWriteCoordinator(&writeCoordinator_);
    worker->setBackgroundJobStarter([this, worker](const wb::BackgroundJobRequest &request, QString *error) {
        if (!worker->busy() || worker->activeSessionId() != request.sessionId
            || worker->activeTurnId() != request.turnId) {
            if (error) *error = QStringLiteral("后台任务来源轮次已失效");
            return QString();
        }
        const auto session = workbench_.session(request.sessionId);
        const auto project = workbench_.project(session.projectId);
        if (project.id.isEmpty() || wb::FileWriteCoordinator::pathKey(project.path)
                                        != wb::FileWriteCoordinator::pathKey(request.projectPath)) {
            if (error) *error = QStringLiteral("后台任务项目目录已变更");
            return QString();
        }
        BackgroundJobManager::StartRequest job;
        job.projectId = project.id;
        job.sessionId = request.sessionId;
        job.turnId = request.turnId;
        job.title = request.title;
        job.projectPath = project.path;
        job.command = request.command;
        job.shell = request.shell;
        job.timeoutMs = request.timeoutMs;
        const wb::RuntimeLayout runtime(dataDirectory_);
        for (const auto tool : {wb::RuntimeLayout::Tool::Git, wb::RuntimeLayout::Tool::Python}) {
            const QString executable = runtime.findTool(tool, {}, {}, false);
            if (!executable.isEmpty()) job.toolDirectories << QFileInfo(executable).absolutePath();
        }
        const QString id = jobs_.start(job, error);
        if (!id.isEmpty()) {
            jobLeases_.insert(id, {project.path,
                {request.sessionId, request.turnId, request.itemId}});
            const QString status = jobs_.detail(id).value("status").toString();
            if (status != "starting" && status != "running") {
                const JobLease lease = jobLeases_.take(id);
                writeCoordinator_.releaseCommand(lease.projectPath, lease.owner);
            }
        }
        return id;
    });
    for (auto it = temporaryKeys_.cbegin(); it != temporaryKeys_.cend(); ++it)
        worker->setTemporaryKey(it.key(), it.value());
    workers_.insert(worker);
    attachWorker(worker);
    return worker;
}

void RpcService::attachWorker(wb::Workbench *worker) {
    connect(worker, &wb::Workbench::changed, this, [this, worker]() {
        event("changed", {{"sessionId", worker->activeSessionId()}, {"turnId", worker->activeTurnId()}});
    });
    connect(worker, &wb::Workbench::statusChanged, this, [this, worker](const QString &status) {
        event("status", {{"sessionId", worker->activeSessionId()}, {"turnId", worker->activeTurnId()}, {"text", status}});
    });
    connect(worker, &wb::Workbench::approvalRequired, this, [this, worker]() {
        auto value = pendingJson(worker->pending(), *worker);
        value.insert("sessionId", worker->activeSessionId());
        value.insert("turnId", worker->activeTurnId());
        event("approval", value);
    });
    connect(worker, &wb::Workbench::turnFinished, this, [this, worker](bool success, const QString &reason) {
        const QString sessionId = worker->activeSessionId();
        const QString turnId = worker->activeTurnId();
        event("finished", {{"sessionId", sessionId}, {"turnId", turnId},
                           {"success", success}, {"reason", reason}});
        QTimer::singleShot(0, this, [this, worker]() { disposeWorker(worker); });
    });
    connect(worker, &wb::Workbench::outputDelta, this, [this](const QString &sessionId, const QString &value) {
        event("assistantDelta", {{"sessionId", sessionId}, {"text", value}});
    });
    connect(worker, &wb::Workbench::toolOutputDelta, this, [this](const QString &sessionId, const QString &value) {
        event("toolDelta", {{"sessionId", sessionId}, {"text", value}});
    });
    connect(worker, &wb::Workbench::workflowRoute, this, [this](const QString &sessionId, const QString &turnId, QJsonObject route) {
        route.insert("sessionId", sessionId); route.insert("turnId",turnId);
        event("workflowRoute",route);
    });
    connect(worker, &wb::Workbench::turnStarted, this, [this, worker](const QString &sessionId, const QString &turnId) {
        workersBySession_.insert(sessionId, worker);
        workersByTurn_.insert(turnId, worker);
        const auto route = worker->activeRoute();
        event("turnStarted", {{"sessionId", sessionId}, {"turnId", turnId},
                              {"routeId", route.value("routeId")}, {"routeName", route.value("routeName")},
                              {"routeReason", route.value("reason")}});
    });
    connect(worker, &wb::Workbench::turnCompleted, this, [this](const QString &sessionId, const QString &turnId, const QString &status, const QString &reason) {
        event("turnCompleted", {{"sessionId", sessionId}, {"turnId", turnId}, {"status", status}, {"reason", reason}});
    });
    connect(worker, &wb::Workbench::itemStarted, this, [this](const QString &sessionId, const QString &turnId, const QString &itemId, const QString &type, const QJsonObject &data) {
        event("itemStarted", {{"sessionId", sessionId}, {"turnId", turnId}, {"itemId", itemId}, {"type", type}, {"data", data}});
    });
    connect(worker, &wb::Workbench::itemDelta, this, [this](const QString &sessionId, const QString &turnId, const QString &itemId, const QString &type, const QString &delta) {
        event("itemDelta", {{"sessionId", sessionId}, {"turnId", turnId}, {"itemId", itemId}, {"type", type}, {"delta", delta}});
    });
    connect(worker, &wb::Workbench::itemCompleted, this, [this](const QString &sessionId, const QString &turnId, const QString &itemId, const QString &type, const QJsonObject &data) {
        event("itemCompleted", {{"sessionId", sessionId}, {"turnId", turnId}, {"itemId", itemId}, {"type", type}, {"data", data}});
    });
}

void RpcService::disposeWorker(wb::Workbench *worker) {
    if (!worker || !workers_.contains(worker) || worker->busy()) return;
    workers_.remove(worker);
    // Workbench clears its active IDs after emitting turnFinished, before this
    // deferred cleanup runs. Remove by pointer rather than reading those IDs.
    for (auto it = workersBySession_.begin(); it != workersBySession_.end(); )
        it = it.value() == worker ? workersBySession_.erase(it) : ++it;
    for (auto it = workersByTurn_.begin(); it != workersByTurn_.end(); )
        it = it.value() == worker ? workersByTurn_.erase(it) : ++it;
    worker->deleteLater();
}

wb::Workbench *RpcService::workerFor(const QJsonObject &params, QString &error) const {
    const QString turnId = params.value("turnId").toString();
    const QString sessionId = params.value("sessionId").toString();
    wb::Workbench *worker = nullptr;
    if (!turnId.isEmpty()) worker = workersByTurn_.value(turnId, nullptr);
    else if (!sessionId.isEmpty()) worker = workersBySession_.value(sessionId, nullptr);
    else {
        for (wb::Workbench *candidate : workers_) {
            if (!candidate->busy()) continue;
            if (worker) { error = QStringLiteral("多个任务正在运行，请指定 turnId 或 sessionId"); return nullptr; }
            worker = candidate;
        }
    }
    if (!worker || !worker->busy() || (!sessionId.isEmpty() && worker->activeSessionId() != sessionId)) {
        error = QStringLiteral("指定会话或轮次没有运行中的任务");
        return nullptr;
    }
    return worker;
}

QJsonObject RpcService::activeState(wb::Workbench *worker, bool includePending) const {
    if (!worker || !worker->busy())
        return {{"busy", false}, {"sessionId", ""}, {"turnId", ""},
                {"autoApproveTurn", false}, {"pending", QJsonObject{}}};
    const QString sessionId = worker->activeSessionId();
    const auto session = workbench_.session(sessionId);
    const auto project = workbench_.project(session.projectId);
    QJsonObject state{{"busy", true}, {"sessionId", sessionId}, {"turnId", worker->activeTurnId()},
                      {"projectId", session.projectId}, {"workspaceRoot", project.path},
                      {"providerId", worker->activeProvider().id},
                      {"providerKind", worker->activeProvider().kind},
                      {"modalities", QJsonArray::fromStringList(worker->activeProvider().modalities)},
                      {"modelCallsUsed", worker->modelCallsUsed()},
                      {"modelCallBudget", worker->modelCallBudget()},
                      {"sessionAutoApprove", worker->sessionAutoApprove(sessionId)},
                      {"sessionFullAutoApprove", worker->sessionFullAutoApprove(sessionId)},
                      {"autoApproveTurn", worker->autoApproveTurn()}};
    if (includePending) state.insert("pending", pendingJson(worker->pending(), *worker));
    else state.insert("pendingName", worker->pending().name);
    return state;
}

QJsonArray RpcService::activeTaskList() const {
    QJsonArray values;
    for (wb::Workbench *worker : workers_) if (worker->busy()) values.append(activeState(worker, false));
    return values;
}

bool RpcService::hasActiveProject(const QString &projectId) const {
    if (projectId.isEmpty()) return false;
    for (wb::Workbench *worker : workers_) {
        if (worker->busy() && workbench_.session(worker->activeSessionId()).projectId == projectId) return true;
    }
    for (const QJsonValue &value : jobs_.list()) {
        const QJsonObject job = value.toObject();
        const QString status = job.value("status").toString();
        if (job.value("projectId").toString() == projectId
            && (status == "starting" || status == "running")) return true;
    }
    return false;
}

void RpcService::event(const QString &name, const QJsonObject &data) {
    QJsonObject value = data;
    value.insert("event", name);
    emit eventReady(value);
}

QJsonObject RpcService::dispatch(const QJsonObject &request) {
    const auto id = request.value("id");
    const QString method = request.value("method").toString();
    const auto p = request.value("params").toObject();
    QJsonValue result;
    QString error;
    if (method == "initialize") {
        result = QJsonObject{{"protocolVersion", 2}, {"capabilities", QJsonArray{"turns", "events", "steer", "interrupt", "answerQuestion", "itemStream", "projectSessionCrud", "branchSession", "workflowV1", "workflowGraphV2", "workflowDecisionTestV1", "modelCallDetailV1", "dueSchedules", "multiClientLocal", "multiTaskV1", "fileWriteConflictV1", "backgroundJobsV1", "runtimeLayoutV1", "sessionApprovalScopeV1", "modelCatalogV1", "attachmentsV1"}},
                             {"maxConcurrentTasks", 8}};
    } else if (method == "projects") {
        QJsonArray values; for (const auto &v : workbench_.projects()) values.append(projectJson(v)); result = values;
    } else if (method == "project") result = projectJson(workbench_.project(p.value("id").toString()));
    else if (method == "addProject") {
        const QString value = workbench_.addProject(p.value("path").toString(), p.value("name").toString());
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "updateProject") {
        if (!p.value("path").toString().isEmpty() && hasActiveProject(p.value("projectId").toString()))
            error = "该项目有任务正在运行，暂不能更改目录";
        else {
            const bool ok = workbench_.updateProject(p.value("projectId").toString(),
                                                     p.value("name").toString(), p.value("path").toString());
            if (!ok) error = workbench_.lastError(); else result = true;
        }
    } else if (method == "renameProject") {
        const bool ok = workbench_.renameProject(p.value("projectId").toString(), p.value("name").toString());
        if (!ok) error = workbench_.lastError(); else result = true;
    } else if (method == "deleteProject") {
        if (hasActiveProject(p.value("projectId").toString())) error = "该项目有任务正在运行，暂不能删除";
        else {
            const bool ok = workbench_.deleteProject(p.value("projectId").toString());
            if (!ok) error = workbench_.lastError(); else result = true;
        }
    } else if (method == "getWorkflow") {
        const QJsonObject value = workbench_.workflow(p.value("projectId").toString());
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "getDefaultWorkflow") {
        if (p.value("preset") == "specialists") {
            const auto config=workbench_.capabilityConfig();
            if (config.isEmpty()) error=workbench_.lastError();
            else result=wb::specialistWorkflow(config);
        } else if (p.value("preset")=="direct") result=wb::directWorkflow();
        else if (p.value("preset")=="team") result=wb::teamWorkflow();
        else if (p.value("preset")=="loop") result=wb::loopWorkflow();
        else result = wb::defaultWorkflow();
    } else if (method == "testWorkflowDecision") {
        const auto id=workbench_.testWorkflowDecision(p);
        if (id.isEmpty()) error=workbench_.lastError();
        else result=QJsonObject{{"testId",id}};
    } else if (method == "getGlobalWorkflow") {
        const QJsonObject value = workbench_.globalWorkflow();
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "previewWorkflow") {
        if ((p.contains("definition") && p.value("definition").toObject().isEmpty())
            || (p.contains("trigger") && !p.value("trigger").isString())
            || (p.contains("inspectRouteId") && !p.value("inspectRouteId").isString())
            || (p.contains("projectId") && !p.value("projectId").isString())) {
            error = "工作流预览参数无效";
        } else {
            const auto value = workbench_.previewWorkflow(p.value("prompt").toString(), p.value("trigger").toString("chat"),
                p.value("projectId").toString(), p.value("definition").toObject(), p.value("inspectRouteId").toString());
            if (value.isEmpty()) error = workbench_.lastError(); else result = value;
        }
    } else if (method == "getExecutionFlow") {
        const QJsonObject value = workbench_.executionFlow(p.value("projectId").toString());
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "getGeneralFlowRules") {
        const QJsonObject value = workbench_.generalFlowRules();
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "getCapabilityConfig") {
        const QJsonObject value = workbench_.capabilityConfig();
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "saveCapabilityConfig") {
        const QJsonValue revision = p.value("expectedRevision");
        if (!revision.isDouble() || revision.toInteger(-1) < 0
            || revision.toInteger(-1) > std::numeric_limits<int>::max()
            || !p.value("config").isObject()) error = "能力配置参数无效";
        else {
            const QJsonObject value = workbench_.saveCapabilityConfig(p.value("config").toObject(), int(revision.toInteger()));
            if (value.isEmpty()) error = workbench_.lastError(); else result = value;
        }
    } else if (method == "saveGeneralFlowRules") {
        const QJsonValue revision = p.value("expectedRevision");
        if (!revision.isDouble() || revision.toInteger(-1) < 0
            || revision.toInteger(-1) > std::numeric_limits<int>::max()
            || !p.value("rules").isObject()) error = "工作流节点规则参数无效";
        else {
            const QJsonObject value = workbench_.saveGeneralFlowRules(p.value("rules").toObject(), int(revision.toInteger()));
            if (value.isEmpty()) error = workbench_.lastError(); else result = value;
        }
    } else if (method == "saveGlobalWorkflow") {
        const QJsonValue revision = p.value("expectedRevision");
        if (!revision.isDouble() || revision.toInteger(-1) < 0
            || revision.toInteger(-1) > std::numeric_limits<int>::max()
            || !p.value("definition").isObject()) error = "工作流参数无效";
        else {
            const QJsonObject value = workbench_.saveGlobalWorkflow(p.value("definition").toObject(), int(revision.toInteger()));
            if (value.isEmpty()) error = workbench_.lastError(); else result = value;
        }
    } else if (method == "saveWorkflow") {
        const QJsonValue revision = p.value("expectedRevision");
        if (!revision.isDouble() || revision.toInteger(-1) < 0
            || revision.toInteger(-1) > std::numeric_limits<int>::max()
            || !p.value("definition").isObject()) {
            error = "工作流参数无效";
        } else {
            const QJsonObject value = workbench_.saveWorkflow(p.value("projectId").toString(),
                                                               p.value("definition").toObject(), int(revision.toInteger()));
            if (value.isEmpty()) error = workbench_.lastError(); else result = value;
        }
    } else if (method == "sessions") {
        QJsonArray values; for (const auto &v : workbench_.sessions(p.value("projectId").toString())) values.append(sessionJson(v)); result = values;
    } else if (method == "session") result = sessionJson(workbench_.session(p.value("id").toString()));
    else if (method == "addSession") {
        const QString value = workbench_.addSession(p.value("projectId").toString(), p.value("title").toString(), p.value("providerId").toString());
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "renameSession") {
        const bool ok = workbench_.renameSession(p.value("sessionId").toString(), p.value("title").toString());
        if (!ok) error = workbench_.lastError(); else result = true;
    } else if (method == "deleteSession") {
        if (wb::Workbench *running = workersBySession_.value(p.value("sessionId").toString(), nullptr);
            running && running->busy()) error = "该会话有任务正在运行，暂不能删除";
        else if ([this, &p]() {
            for (const QJsonValue &value : jobs_.list(p.value("sessionId").toString())) {
                const QString status = value.toObject().value("status").toString();
                if (status == "starting" || status == "running") return true;
            }
            return false;
        }()) error = "该会话有后台任务正在运行，暂不能删除";
        else {
            const bool ok = workbench_.deleteSession(p.value("sessionId").toString());
            if (!ok) error = workbench_.lastError(); else result = true;
        }
    } else if (method == "branchSession") {
        const QJsonValue cutoff = p.value("throughMessageId");
        if (!cutoff.isUndefined() && (!cutoff.isDouble() || cutoff.toInteger(-1) <= 0)) {
            error = "throughMessageId 必须是正整数";
        } else {
            const QString value = workbench_.branchSession(p.value("sessionId").toString(),
                                                            p.value("title").toString(), cutoff.toInteger());
            if (value.isEmpty()) error = workbench_.lastError(); else result = value;
        }
    } else if (method == "sessionAutoApprove") {
        const QString sessionId = p.value("sessionId").toString();
        if (workbench_.session(sessionId).id.isEmpty()) error = "会话不存在";
        else result = workbench_.sessionAutoApprove(sessionId);
    } else if (method == "sessionFullAutoApprove") {
        const QString sessionId = p.value("sessionId").toString();
        if (workbench_.session(sessionId).id.isEmpty()) error = "会话不存在";
        else result = workbench_.sessionFullAutoApprove(sessionId);
    } else if (method == "setSessionAutoApprove") {
        const QString sessionId = p.value("sessionId").toString();
        if (!p.value("enabled").isBool()) error = "enabled 必须是布尔值";
        else {
            wb::Workbench *owner = workersBySession_.value(sessionId, nullptr);
            if (!owner || !owner->busy()) owner = &workbench_;
            if (owner->setSessionAutoApprove(sessionId, p.value("enabled").toBool())) result = true;
            else error = owner->lastError();
        }
    } else if (method == "setSessionFullAutoApprove") {
        const QString sessionId = p.value("sessionId").toString();
        if (!p.value("enabled").isBool()) error = "enabled 必须是布尔值";
        else {
            wb::Workbench *owner = workersBySession_.value(sessionId, nullptr);
            if (!owner || !owner->busy()) owner = &workbench_;
            if (owner->setSessionFullAutoApprove(sessionId, p.value("enabled").toBool())) result = true;
            else error = owner->lastError();
        }
    } else if (method == "messages") {
        QJsonArray values; for (const auto &v : workbench_.messages(p.value("sessionId").toString())) values.append(messageJson(v)); result = values;
    } else if (method == "turns") {
        QJsonArray values; for (const auto &v : workbench_.turns(p.value("sessionId").toString())) values.append(turnJson(v)); result = values;
    } else if (method == "events") {
        QJsonArray values; for (const auto &v : workbench_.events(p.value("sessionId").toString(), p.value("afterId").toInteger(),
                                                                  p.value("limit").toInt(500), p.value("turnId").toString()))
            values.append(storedEventJson(v));
        result = values;
    } else if (method == "modelCallDetail") {
        const QString itemId = p.value("itemId").toString();
        const qint64 offset = p.value("bodyOffset").toInteger(0);
        const qint64 requestedLimit = p.value("bodyLimit").toInteger(200000);
        if (itemId.isEmpty() || offset < 0 || offset > std::numeric_limits<int>::max() || requestedLimit < 1) {
            error = "模型调用详情参数无效";
        } else {
            const int limit = int(qMin<qint64>(requestedLimit, 400000));
            result = workbench_.modelCallDetail(itemId, int(offset), limit);
        }
    } else if (method == "runtimeInfo") {
        const wb::RuntimeLayout runtime(dataDirectory_);
        QJsonObject tools;
        for (const auto tool : {wb::RuntimeLayout::Tool::Git, wb::RuntimeLayout::Tool::Python}) {
            const QString name = tool == wb::RuntimeLayout::Tool::Git ? QStringLiteral("git") : QStringLiteral("python");
            const QString bundled = runtime.findTool(tool, {}, {}, false);
            tools.insert(name, QJsonObject{{"executable", runtime.findTool(tool)},
                                           {"bundled", !bundled.isEmpty()},
                                           {"versions", QJsonArray::fromStringList(runtime.installedVersions(tool))},
                                           {"installDirectory", runtime.versionsPath(tool)}});
        }
        result = QJsonObject{{"root", runtime.root()}, {"jobs", runtime.path(wb::RuntimeLayout::Area::Jobs)},
                             {"tmp", runtime.path(wb::RuntimeLayout::Area::Tmp)}, {"tools", tools}};
    } else if (method == "jobs") result = jobs_.list(p.value("sessionId").toString());
    else if (method == "job") {
        const QString jobId = p.value("jobId").toString();
        const QJsonObject value = jobs_.detail(jobId);
        if (jobId.isEmpty() || value.isEmpty()) error = QStringLiteral("后台任务不存在");
        else result = value;
    } else if (method == "cancelJob") {
        if (jobs_.cancel(p.value("jobId").toString(), &error)) result = true;
    } else if (method == "activeTasks") result = activeTaskList();
    else if (method == "active") {
        const QString sessionId = p.value("sessionId").toString();
        const QString turnId = p.value("turnId").toString();
        if (!turnId.isEmpty()) result = activeState(workersByTurn_.value(turnId, nullptr));
        else if (!sessionId.isEmpty()) result = activeState(workersBySession_.value(sessionId, nullptr));
        else {
            const QJsonArray tasks = activeTaskList();
            if (tasks.size() == 1) result = activeState(workersBySession_.value(tasks.first().toObject().value("sessionId").toString()));
            else if (tasks.isEmpty()) result = activeState(nullptr);
            else result = QJsonObject{{"busy", true}, {"multiTask", true}, {"count", tasks.size()},
                                      {"sessionId", ""}, {"turnId", ""}, {"pending", QJsonObject{}}};
        }
    } else if (method == "pending") {
        wb::Workbench *worker = workerFor(p, error);
        if (worker) result = pendingJson(worker->pending(), *worker);
        else if (activeTaskList().isEmpty()) { error.clear(); result = pendingJson({}, workbench_); }
    }
    else if (method == "modelCatalog") result = wb::modelCatalog();
    else if (method == "providers") {
        QJsonArray values; for (const auto &v : workbench_.providers()) values.append(providerJson(v)); result = values;
    } else if (method == "saveProvider") {
        const auto v = p.value("provider").toObject();
          const wb::Provider previous = workbench_.provider(v.value("id").toString());
          const bool enabled = v.contains("enabled") ? v.value("enabled").toBool(true)
              : previous.id.isEmpty() ? true : previous.enabled;
        QStringList modalities;
        for (const auto &value : v.value("modalities").toArray()) modalities << value.toString();
          wb::Provider item{v.value("id").toString(), v.value("name").toString(), v.value("kind").toString(), v.value("url").toString(), v.value("model").toString(), v.value("keyEnv").toString(), v.value("platformId").toString(), v.value("credentialRef").toString(), modalities, enabled};
        const QString value = workbench_.saveProvider(item);
        if (value.isEmpty()) error = workbench_.lastError();
        else {
            const QString key = p.value("key").toString();
            if (!key.isEmpty()) {
                workbench_.setTemporaryKey(value, key);
                temporaryKeys_.insert(value, key);
                for (wb::Workbench *worker : workers_) worker->setTemporaryKey(value, key);
            }
            result = value;
        }
    } else if (method == "setProviderEnabled") {
        if (!p.value("enabled").isBool()) error = "请提供启用状态";
        else if (!workbench_.setProviderEnabled(p.value("providerId").toString(), p.value("enabled").toBool()))
            error = workbench_.lastError();
        else result = true;
    } else if (method == "deleteProvider") {
        if (!workbench_.deleteProvider(p.value("providerId").toString())) error = workbench_.lastError();
        else result = true;
    } else if (method == "setProviderKey") {
        const bool ok = workbench_.setProviderKey(p.value("providerId").toString(), p.value("key").toString(), p.value("persist").toBool());
        if (!ok) error = workbench_.lastError();
        else {
            if (p.value("persist").toBool()) temporaryKeys_.remove(p.value("providerId").toString());
            else temporaryKeys_.insert(p.value("providerId").toString(), p.value("key").toString());
            for (wb::Workbench *worker : workers_)
                worker->setProviderKey(p.value("providerId").toString(), p.value("key").toString(), false);
            result = true;
        }
    } else if (method == "clearProviderKey") {
        const bool ok = workbench_.clearProviderKey(p.value("providerId").toString());
        if (!ok) error = workbench_.lastError();
        else {
            temporaryKeys_.remove(p.value("providerId").toString());
            for (wb::Workbench *worker : workers_) worker->clearProviderKey(p.value("providerId").toString());
            result = true;
        }
    } else if (method == "keySource") result = workbench_.keySource(p.value("providerId").toString());
    else if (method == "testProvider") {
        const bool ok = workbench_.testProvider(p.value("providerId").toString());
        if (!ok) error = workbench_.lastError(); else result = true;
    } else if (method == "usage") {
        const auto u = workbench_.usage(p.value("sessionId").toString());
        result = QJsonObject{{"input", u.input}, {"output", u.output}, {"complete", u.complete}};
    } else if (method == "schedules") {
        QJsonArray values; for (const auto &v : workbench_.schedules(p.value("projectId").toString())) values.append(scheduleJson(v)); result = values;
    } else if (method == "dueSchedules") {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        QJsonArray values;
        for (const auto &schedule : workbench_.schedules(p.value("projectId").toString())) {
            const QDateTime next = QDateTime::fromString(schedule.nextAt, Qt::ISODateWithMs);
            if (schedule.enabled && next.isValid() && next <= now) values.append(scheduleJson(schedule));
        }
        result = values;
    } else if (method == "addSchedule") {
        wb::Schedule s; s.projectId = p.value("projectId").toString(); s.sourceSessionId = p.value("sourceSessionId").toString();
        s.name = p.value("name").toString(); s.prompt = p.value("prompt").toString(); s.providerId = p.value("providerId").toString(); s.intervalMinutes = p.value("intervalMinutes").toInt();
        const QString value = workbench_.addSchedule(s);
        if (value.isEmpty()) error = workbench_.lastError(); else result = value;
    } else if (method == "setScheduleEnabled") {
        const bool ok = workbench_.setScheduleEnabled(p.value("id").toString(), p.value("enabled").toBool());
        if (!ok) error = workbench_.lastError(); else result = true;
    } else if (method == "runSchedule") {
        wb::Workbench *worker = createWorker(error);
        if (worker) {
            const QString value = worker->startSchedule(p.value("id").toString(), p.value("force").toBool(),
                                                        p.value("unattended").toBool());
            if (value.isEmpty()) { error = worker->lastError(); disposeWorker(worker); }
            else result = value;
        }
    } else if (method == "getPrompt") {
        result = p.value("scope") == "project" ? workbench_.project(p.value("projectId").toString()).prompt
                 : p.value("scope") == "base" ? workbench_.basePrompt() : workbench_.globalPrompt();
    } else if (method == "getDefaultBasePrompt") result = workbench_.defaultBasePrompt();
    else if (method == "getModelCallCheckpoint") result = workbench_.modelCallCheckpoint();
    else if (method == "setModelCallCheckpoint")
        error = "固定模型调用检查点已停用；模型根据任务结果决定何时结束";
    else if (method == "getEffectivePrompt") result = workbench_.effectivePrompt(p.value("projectId").toString());
    else if (method == "previewPrompt") result = workbench_.previewPrompt(p.value("projectId").toString(), p.value("base").toString(), p.value("global").toString(), p.value("projectRules").toString());
    else if (method == "setPrompt") {
        const bool ok = p.value("scope") == "project" ? workbench_.setProjectPrompt(p.value("projectId").toString(), p.value("text").toString())
                      : p.value("scope") == "base" ? workbench_.setBasePrompt(p.value("text").toString()) : workbench_.setGlobalPrompt(p.value("text").toString());
        if (!ok) error = workbench_.lastError(); else result = true;
    } else if (method == "listFiles") result = workbench_.listFiles(p.value("projectId").toString());
    else if (method == "readFile") result = workbench_.readFile(p.value("projectId").toString(), p.value("path").toString());
    else if (method == "uploadAttachment") {
        const QString sourcePath = p.value("sourcePath").toString();
        QByteArray bytes;
        QString fileName = p.value("fileName").toString();
        if (!sourcePath.isEmpty()) {
            QFile file(sourcePath);
            if (!file.open(QIODevice::ReadOnly)) error = "无法读取所选附件";
            else if (file.size() > 20 * 1024 * 1024) error = "附件不能超过 20 MiB";
            else { bytes = file.readAll(); if (fileName.isEmpty()) fileName = QFileInfo(sourcePath).fileName(); }
        } else bytes = QByteArray::fromBase64(p.value("dataBase64").toString().toLatin1());
        if (error.isEmpty()) {
            QMimeDatabase database;
            const QString detected = database.mimeTypeForFileNameAndData(fileName, bytes).name();
            const QJsonObject item = workbench_.importAttachment(p.value("sessionId").toString(), fileName, bytes, detected);
            if (item.isEmpty()) error = workbench_.lastError(); else result = item;
        }
    }
    else if (method == "start") {
        const QString sessionId = p.value("sessionId").toString();
        if (wb::Workbench *current = workersBySession_.value(sessionId, nullptr); current && current->busy())
            error = "该会话已有任务正在运行；请使用 steer 补充指令";
        else if (wb::Workbench *worker = createWorker(error)) {
            const bool ok = worker->start(sessionId, p.value("prompt").toString(),
                                          p.value("providerId").toString(), p.value("autoApprove").toBool(),
                                          p.value("attachmentIds").toArray());
            if (!ok) { error = worker->lastError(); disposeWorker(worker); }
            else result = QJsonObject{{"turnId", worker->activeTurnId()}};
        }
    } else if (method == "steer") {
        if (wb::Workbench *worker = workerFor(p, error)) {
            const bool ok = worker->steer(p.value("sessionId").toString(), p.value("text").toString(),
                                          p.value("attachmentIds").toArray());
            if (!ok) error = worker->lastError(); else result = QJsonObject{{"turnId", worker->activeTurnId()}};
        }
    } else if (method == "answerQuestion") {
        if (wb::Workbench *worker = workerFor(p, error)) {
            const bool ok = worker->answerQuestion(p);
            if (!ok) error = worker->lastError(); else result = true;
        }
    } else if (method == "approve") {
        if (wb::Workbench *worker = workerFor(p, error)) {
            const bool ok = worker->approve(p.value("accepted").toBool());
            if (!ok) error = worker->lastError(); else result = true;
        }
    } else if (method == "approveTurn") {
        if (p.value("turnId").toString().isEmpty()) error = "请指定待审批轮次 turnId";
        else if (wb::Workbench *worker = workerFor(p, error)) {
            const bool ok = worker->approveForTurn();
            if (!ok) error = worker->lastError(); else result = true;
        }
    } else if (method == "approveSession") {
        if (p.value("turnId").toString().isEmpty()) error = "请指定待审批轮次 turnId";
        else if (wb::Workbench *worker = workerFor(p, error)) {
            const bool ok = worker->approveForSession();
            if (!ok) error = worker->lastError(); else result = true;
        }
    } else if (method == "approveSessionAll") {
        if (p.value("turnId").toString().isEmpty()) error = "请指定待审批轮次 turnId";
        else if (wb::Workbench *worker = workerFor(p, error)) {
            const bool ok = worker->approveForSessionAll();
            if (!ok) error = worker->lastError(); else result = true;
        }
    } else if (method == "continueModelCalls") {
        if (p.value("turnId").toString().isEmpty()) error = "请指定待继续轮次 turnId";
        else if (wb::Workbench *worker = workerFor(p, error)) {
            const QJsonValue value = p.value("additional");
            const qint64 additional = value.isUndefined() ? 20 : value.toInteger(-1);
            if ((!value.isUndefined() && !value.isDouble()) || additional < 1 || additional > 200)
                error = "追加调用次数须为 1 到 200 的整数";
            else if (!worker->continueModelCalls(int(additional))) error = worker->lastError();
            else result = true;
        }
    } else if (method == "interrupt" || method == "cancel") {
        if (wb::Workbench *worker = workerFor(p, error)) { worker->cancel(); result = true; }
        else if (activeTaskList().isEmpty() && p.value("turnId").toString().isEmpty()
                 && p.value("sessionId").toString().isEmpty()) { error.clear(); result = true; }
    }
    else error = "未知方法：" + method;
    if (error.isEmpty()) return {{"id", id}, {"ok", true}, {"result", result}};
    return {{"id", id}, {"ok", false}, {"error", error}};
}
