#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>
#include <workbench/gateway.hpp>

#include <QJsonDocument>
#include <QNetworkRequest>
#include <QTimer>
#include <QUuid>

namespace wb {

QString Workbench::testWorkflowDecision(const QJsonObject &params) {
    const auto task=params.value("prompt").toString().trimmed();
    const auto trigger=params.value("trigger").toString("chat");
    const auto id=params.value("nodeId").toString();
    if (task.isEmpty() || task.size()>100000 || (trigger!="chat" && trigger!="schedule")) {
        error_="请输入有效示例并选择触发方式"; return {};
    }
    if (pendingDecisionTests_>=4) {error_="请等待已发出的工作流试判完成"; return {};}
    const auto draft=upgradeWorkflow(params.value("definition").toObject(),&error_);
    if (draft.isEmpty() || !validateWorkflow(draft,providers(),&error_)) return {};
    const auto config=capabilityConfig();
    if (config.isEmpty()) return {};
    const auto resolved=resolveWorkflow(draft,config,trigger);
    WorkflowRun run;
    run.reset(resolved.definition,resolved.preview);
    const auto n=run.node(id);
    if (n.value("type")!="condition" && n.value("type")!="loop") {error_="请先选择条件或循环节点";return {};}
    const auto system=run.decisionPrompt(id);
    if (system.isEmpty()) {error_="此触发方式没有可走的出口";return {};}
    const auto provider=store_.provider(params.value("providerId").toString());
    if (provider.id.isEmpty() || !provider.enabled || provider.model.isEmpty()) {
        error_="请指定已启用的模型连接"; return {};
    }
    // Explicit sample only. No project history, attachments, action tools or turn.
    const auto key=keyForProvider(provider);
    const auto request=Gateway::build(provider,system,{{0,{},"user",task,{},{}}},key,false,true);
    QNetworkRequest http(request.url);
    http.setTransferTimeout(90000);
    for (auto it=request.headers.cbegin();it!=request.headers.cend();++it) http.setRawHeader(it.key(),it.value());
    const QString testId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    ++pendingDecisionTests_;
    auto *reply=network_.post(http,QJsonDocument(request.body).toJson(QJsonDocument::Compact));
    connect(reply,&QNetworkReply::finished,this,[this,reply,provider,run,id,testId,key]{
        --pendingDecisionTests_;
        const auto bytes=reply->readAll();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString error;
        QJsonObject result;
        if (reply->error()!=QNetworkReply::NoError || status>=400) {
            error=Gateway::describeFailure(status,reply->errorString(),bytes);
        } else {
            ModelStream stream(provider);
            stream.append(bytes);
            const auto response=stream.finish();
            if (!response.error.isEmpty()) error=response.error;
            else if (!response.calls.isEmpty()) error="试判节点禁止调用工具";
            else result=run.parseDecision(id,response.content,&error);
            result.insert("inputTokens",response.inputTokens);
            result.insert("outputTokens",response.outputTokens);
        }
        reply->deleteLater();
        if (!key.isEmpty()) error.replace(key,"[已隐藏]");
        result.insert("ok",error.isEmpty());
        result.insert("error",error);
        result.insert("testId",testId);
        emit workflowDecisionTest(result);
    });
    return testId;
}

bool Workbench::isDecision() const {
    const auto type=activeAgents_.value(activeAgentIndex_).value("type");
    return type=="condition" || type=="loop";
}

// Only the selected path activates providers. A disabled or unrelated model on
// another branch must not prevent this one from running.
bool Workbench::prepareVisit(QString id) {
    auto n=run_.node(id);
    while (n.value("type")=="agent" && !n.value("enabled").toBool(true)) {
        const auto skipped=run_.edge(id);
        const QJsonObject data{{"nodeId",id},{"reason","已停用"},{"to",skipped.value("to")}};
        if (activeTurnId_.isEmpty()) initialSkips_.append(data);
        else if (!store_.appendEvent(activeTurnId_,"workflow.skipped",data)) {error_=store_.lastError();return false;}
        id=skipped.value("to").toString();
        n=run_.node(id);
    }
    if (n.value("type")=="end") {
        if (!candidateAnswer_) {error_="工作流到达结束节点，但没有智能体答复";return false;}
        if (!store_.publishWorkflowAnswer(activeSessionId_,candidateAnswer_)) {error_=store_.lastError();return false;}
        store_.appendEvent(activeTurnId_,"workflow.end",{{"nodeId",id},{"messageId",candidateAnswer_}});
        emit changed();
        finish(true,"完成");
        return true;
    }
    if (n.isEmpty()) {error_="工作流连线的目标节点不存在";return false;}
    const auto provider=frozenProviders_.value(n.value("providerId").toString());
    if (provider.id.isEmpty() || provider.model.isEmpty() || !provider.enabled) {
        error_="工作流节点「"+n.value("name").toString()+"」需要已启用的模型连接";return false;
    }
    for (const auto &mode : requiredModalities_) {
        if (!provider.modalities.contains(mode) || provider.kind=="ollama" || (mode=="video" && provider.kind!="openai")) {
            error_="工作流节点「"+n.value("name").toString()+"」使用的模型不支持本轮附件："+mode;
            return false;
        }
    }
    auto visit=run_.visit(id);
    if (visit.value("type")!="agent") {
        // Never expose a tool to routing/loop models even if draft data included extra fields.
        visit.insert("capabilityIds",QJsonArray{});
        visit.insert("tools",false);
        if (run_.decisionPrompt(id).isEmpty()) {error_="条件节点缺少可用出口";return false;}
    }
    activeAgents_.append(visit);
    activeAgentProviders_.append(provider);
    return true;
}

void Workbench::runVisit() {
    if (!busy_) return;
    if (!activateAgent(int(activeAgents_.size()-1))) {finish(false,error_);return;}
    const auto n=activeAgents_.last();
    const auto id=n.value("nodeId").toString();
    if (run_.atLimit(id)) {
        auto exit=run_.edge(id,"exit");
        const QString reason="已完成此循环配置的 "+QString::number(n.value("maxIterations").toInt())+" 次迭代，沿退出连线继续";
        exit.insert("reason",reason);
        completeActiveAgent("completed",reason);
        followEdge(exit,true);
        return;
    }
    sendRequest();
}

void Workbench::followEdge(const QJsonObject &choice,bool forced) {
    if (!busy_) return;
    const auto current=activeAgents_.at(activeAgentIndex_);
    if (choice.isEmpty()) {finish(false,"工作流没有可用连线");return;}
    const auto transition=run_.transition(current,choice,forced);
    if (!store_.appendEvent(activeTurnId_,"workflow.transition",transition)) {
        finish(false,store_.lastError());return;
    }
    const auto next=choice.value("to").toString();
    if (isDecision()) {
        const auto dest=run_.node(next);
        QString name=dest.value("name").toString();
        const auto label=choice.value("label").toString().trimmed();
        if (current.value("type")=="loop")
            name=current.value("name").toString()+(choice.value("port")=="body" ? " · 继续" : " · 退出");
        else if (!label.isEmpty() && label.size()<=32) name=label;
        activeRoute_={{"routeId",choice.value("port")},{"routeName",name},{"label",choice.value("label")},{"reason",choice.value("reason")},
                      {"trigger",run_.trigger()},{"nodeId",current.value("nodeId")},{"to",next},
                      {"revision",plan_.value("revision")},{"ruleRevision",plan_.value("ruleRevision")},
                      {"capabilityRevision",plan_.value("capabilityRevision")}};
        QJsonArray selected;
        for (const auto &a : plan_.value("agents").toArray()) if (a.toObject().value("id")==next) selected.append(a);
        activeRoute_.insert("agents",selected);
        if (!store_.appendEvent(activeTurnId_,"workflow.route",activeRoute_)) {finish(false,store_.lastError());return;}
        emit workflowRoute(activeSessionId_,activeTurnId_,activeRoute_);
        if (!busy_) return;
    }
    if (!prepareVisit(next)) {finish(false,error_);return;}
    if (!busy_) return;
    const auto &visit=activeAgents_.last();
    if (!store_.appendEvent(activeTurnId_,"workflow.handoff",{{"from",current.value("id")},
              {"to",visit.value("id")},{"step",steps_}})) {finish(false,store_.lastError());return;}
    const auto turn=activeTurnId_;
    QTimer::singleShot(0,this,[this,turn]{if (busy_ && activeTurnId_==turn) runVisit();});
}

void Workbench::handleDecision(const ModelResponse &response) {
    QString error;
    QJsonObject choice;
    const auto id=activeAgents_.at(activeAgentIndex_).value("nodeId").toString();
    if (!response.calls.isEmpty()) error="工作流决策节点不能请求工具，调用已阻止";
    else choice=run_.parseDecision(id,response.content,&error);
    endItem(activeAssistantItemId_,"assistant",{{"status",error.isEmpty()?"completed":"failed"},
             {"text",response.content},{"error",error},{"durationMs",activeRequestTimer_.elapsed()},
             {"inputTokens",response.inputTokens},{"outputTokens",response.outputTokens},{"usageKnown",response.usageKnown}});
    activeAssistantItemId_.clear();
    if (!error.isEmpty()) {finish(false,error);return;}
    if (!queuedSteer_.isEmpty()) {
        // A correction arrived while routing. Re-evaluate before any side effect.
        const auto turn=activeTurnId_;
        QTimer::singleShot(0,this,[this,turn]{if(busy_ && activeTurnId_==turn) sendRequest();});
        return;
    }
    completeActiveAgent("completed",response.content);
    followEdge(choice);
}

} // namespace wb
