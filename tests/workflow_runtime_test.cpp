#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

namespace {
void check(bool condition, const char *message) {
    if (!condition) { fprintf(stderr, "%s\n", message); exit(1); }
}

QJsonObject agentNode(const QString &id, const QString &name, const QString &providerId,
                      const QString &prompt, bool tools, int x) {
    return {{"id", id}, {"type", "agent"}, {"name", name}, {"providerId", providerId},
            {"prompt", prompt}, {"tools", tools}, {"x", x}, {"y", 120}};
}

QJsonObject twoAgentWorkflow(const QJsonObject &base, const QString &firstProvider, const QString &secondProvider) {
    QJsonArray nodes = base.value("nodes").toArray();
    nodes.replace(1, agentNode("agent-1", "探索智能体", firstProvider, "先读取项目文件并给下一名智能体交接结论。", true, 300));
    nodes.insert(2, agentNode("agent-2", "交付智能体", secondProvider, "依据前序结果给用户最终答复。", false, 570));
    QJsonObject definition = base;
    definition.insert("nodes", nodes);
    definition.insert("edges", QJsonArray{QJsonObject{{"from", "start"}, {"to", "agent-1"}},
                                          QJsonObject{{"from", "agent-1"}, {"to", "agent-2"}},
                                          QJsonObject{{"from", "agent-2"}, {"to", "end"}}});
    return definition;
}

QByteArray response(const QByteArray &content, const QByteArray &toolCall = {}) {
    QByteArray message = "{\"role\":\"assistant\",\"content\":\"" + content + "\"";
    if (!toolCall.isEmpty()) message += ",\"tool_calls\":[" + toolCall + "]";
    message += "}";
    return "{\"choices\":[{\"message\":" + message + "}],\"usage\":{\"prompt_tokens\":10,\"completion_tokens\":2}}";
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "project directory");
    QFile file(projectPath + "/sample.txt");
    check(file.open(QIODevice::WriteOnly), "fixture file");
    check(file.write("source text") == 11, "fixture contents");
    file.close();

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock provider");
    int requests = 0;
    QVector<QJsonObject> requestBodies;
    QVector<QByteArray> requestRawBodies;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        QTcpSocket *socket = server.nextPendingConnection();
        auto *buffer = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer]() {
            *buffer += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = buffer->indexOf("\r\n\r\n");
            if (split < 0) return;
            int length = 0;
            for (const QByteArray &line : buffer->left(split).split('\n'))
                if (line.toLower().startsWith("content-length:")) length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < split + 4 + length) return;
            socket->setProperty("answered", true);
            const QByteArray submittedBytes = buffer->mid(split + 4, length);
            const QJsonObject submitted = QJsonDocument::fromJson(submittedBytes).object();
            requestRawBodies.push_back(submittedBytes);
            requestBodies.push_back(submitted);
            ++requests;
            QByteArray payload;
            const QByteArray requestLine = buffer->left(split).split('\n').first();
            const auto system=submitted.value("messages").toArray().first().toObject().value("content").toString();
            if (system.contains("工作流的决策节点")) {
                check(!submitted.contains("tools"),"decision model has no tools");
                payload=system.contains("触发方式：schedule")
                    ? response(R"({\"port\":\"nightly\",\"reason\":\"按定时规则处理\"})")
                    : response(R"({\"port\":\"delivery\",\"reason\":\"交付用户需要的结果\"})");
            }
            else if (requestLine.contains("/v1/messages"))
                payload = R"({"content":[{"type":"text","text":"anthropic detail"}],"usage":{"input_tokens":7,"output_tokens":3}})";
            else if (requestLine.contains("/api/chat"))
                payload = R"({"message":{"role":"assistant","content":"ollama detail"},"prompt_eval_count":7,"eval_count":3})";
            else if (requests == 1)
                payload = response("checking", R"({"id":"read-1","type":"function","function":{"name":"read_file","arguments":"{\"path\":\"sample.txt\"}"}})");
            else if (requests == 2) payload = response("exploration done");
            else if (requests == 3) payload = response("final answer");
            else if (requests == 4)
                payload = response("illegal call", R"({"id":"forbidden","type":"function","function":{"name":"read_file","arguments":"{\"path\":\"sample.txt\"}"}})");
            else if (requests == 5)
                payload = response("attempt command", R"({"id":"gate-command","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"echo should-not-run\"}"}})");
            else if (requests == 6) payload = response("gate final");
            else if (requests == 7)
                payload = response("same file", R"({"id":"noop-write","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"sample.txt\",\"content\":\"source text\"}"}})");
            else if (requests == 8) payload = response("no-op final");
            else if (requests == 9)
                payload = response("need answer", R"({"id":"gate-question","type":"function","function":{"name":"ask_user","arguments":"{\"question\":\"Continue?\"}"}})");
            else if (requests == 10) payload = response("question final");
            else payload = response("late response");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(payload.size()) + "\r\n\r\n" + payload);
            socket->flush(); socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() { delete buffer; socket->deleteLater(); });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "open core");
    const QString projectId = core.addProject(projectPath);
    const QString url = "http://demo:TEST_SECRET@127.0.0.1:" + QString::number(server.serverPort())
                        + "/v1?api_key=TEST_SECRET";
    const QString explorerProvider = core.saveProvider({{}, "Explorer", "openai", url, "explorer-model", {}});
    const QString deliveryProvider = core.saveProvider({{}, "Delivery", "openai", url, "delivery-model", {}});
    check(!projectId.isEmpty() && !explorerProvider.isEmpty() && !deliveryProvider.isEmpty(), "project and providers");
    core.setTemporaryKey(explorerProvider, "TEST_SECRET");
    check(core.setProjectPrompt(projectId, "UNIQUE_PROJECT_RULE_FOR_MODEL_DETAIL"), "project prompt rule");
    const QJsonObject initial = wb::directWorkflow();
    check(initial.value("revision").toInt(-1) == 0, "default workflow revision");
    const QJsonObject saved = core.saveWorkflow(projectId, twoAgentWorkflow(initial, explorerProvider, deliveryProvider), 0);
    check(saved.value("revision").toInt() == 1, "save two-agent workflow");
    const QString sessionId = core.addSession(projectId, "workflow", explorerProvider);
    check(!sessionId.isEmpty(), "session");

    QEventLoop loop;
    bool finished = false;
    bool succeeded = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool success, const QString &) {
        finished = true; succeeded = success; loop.quit();
    });
    check(core.start(sessionId, "inspect then answer"), "start two-agent turn");
    QJsonObject changed = saved;
    QJsonArray changedNodes = changed.value("nodes").toArray();
    QJsonObject changedAgent = changedNodes.at(2).toObject();
    changedAgent.insert("prompt", "changed during the active turn");
    changedNodes.replace(2, changedAgent); changed.insert("nodes", changedNodes);
    check(core.saveWorkflow(projectId, changed, 1).value("revision").toInt() == 2, "edit future workflow during run");
    wb::Provider editedDelivery = core.provider(deliveryProvider);
    editedDelivery.model = "future-delivery-model";
    check(core.saveProvider(editedDelivery) == deliveryProvider, "edit provider for future turns during run");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && succeeded && requests == 3, "two-agent route completed");
    check(requestBodies.size() == 3, "three model requests");
    check(requestBodies[0].value("model") == "explorer-model"
              && requestBodies[1].value("model") == "explorer-model"
              && requestBodies[2].value("model") == "delivery-model", "provider changed at agent boundary");
    const QJsonArray deliveryHistory = requestBodies[2].value("messages").toArray();
    check(!deliveryHistory.isEmpty() && deliveryHistory.last().toObject().value("role") == "user"
              && deliveryHistory.last().toObject().value("content").toString().contains("exploration done"),
          "next agent receives an explicit user-role handoff after prior assistant output");
    check(!requestBodies[0].value("tools").toArray().isEmpty()
              && requestBodies[2].value("tools").toArray().isEmpty(), "per-agent tool availability");
    const QString deliverySystem = requestBodies[2].value("messages").toArray().first().toObject().value("content").toString();
    check(deliverySystem.contains("依据前序结果") && !deliverySystem.contains("changed during"), "workflow snapshot remains stable");
    bool sawToolInSecondRequest = false;
    for (const QJsonValue &value : requestBodies[1].value("messages").toArray())
        if (value.toObject().value("role") == "tool" && value.toObject().value("content").toString().contains("source text"))
            sawToolInSecondRequest = true;
    check(sawToolInSecondRequest, "tool result handed back to first agent");

    const QVector<wb::Message> messages = core.messages(sessionId);
    bool internalAnswer = false, finalAnswer = false;
    for (const wb::Message &message : messages) {
        if (message.content == "exploration done")
            internalAnswer = message.meta.value("workflow_internal").toBool()
                             && message.meta.value("agent_id") == "agent-1";
        if (message.content == "final answer")
            finalAnswer = !message.meta.value("workflow_internal").toBool()
                          && message.meta.value("agent_id") == "agent-2";
    }
    check(internalAnswer && finalAnswer, "internal handoff and final answer distinguished");
    bool snapshot = false, executionSnapshot = false, firstStarted = false, firstCompleted = false, secondCompleted = false, taggedTool = false;
    int modelStarts = 0, modelCompletions = 0;
    QVector<QString> modelItemIds;
    for (const wb::StoredEvent &event : core.events(sessionId)) {
        if (event.type == "workflow.snapshot") snapshot = event.data.value("definition").toObject().value("revision").toInt() == 1;
        if (event.type == "execution_flow.snapshot") {
            const QJsonObject flow = event.data.value("definition").toObject();
            executionSnapshot = flow.value("schemaVersion").toInt() == 1
                && flow.value("nodes").toArray().size() >= 11
                && flow.value("agentWorkflow").toObject().value("revision").toInt() == 1;
        }
        if (event.type == "agent.started" && event.data.value("agentId") == "agent-1") firstStarted = true;
        if (event.type == "agent.completed" && event.data.value("agentId") == "agent-1")
            firstCompleted = event.data.value("inputTokens").toInt() == 20;
        if (event.type == "agent.completed" && event.data.value("agentId") == "agent-2")
            secondCompleted = event.data.value("inputTokens").toInt() == 10;
        if (event.type == "item.completed" && event.data.value("itemId") == "read-1")
            taggedTool = event.data.value("agentId") == "agent-1";
        if (event.type == "item.started" && event.data.value("type") == "assistant") {
            ++modelStarts;
            modelItemIds.push_back(event.data.value("itemId").toString());
            check(event.data.value("step").toInt() == modelStarts
                      && !event.data.value("providerId").toString().isEmpty()
                      && !event.data.contains("systemPrompt") && !event.data.contains("requestBodyText"),
                  "model request start metadata");
        }
        if (event.type == "item.completed" && event.data.value("type") == "assistant") {
            ++modelCompletions;
            check(event.data.value("status") == "completed"
                      && event.data.value("durationMs").toInteger(-1) >= 0
                      && event.data.value("inputTokens").toInt() == 10
                      && event.data.value("outputTokens").toInt() == 2
                      && event.data.value("usageKnown").toBool(), "model request completion metadata");
        }
    }
    check(snapshot && executionSnapshot && firstStarted && firstCompleted && secondCompleted && taggedTool
              && modelStarts == 3 && modelCompletions == 3,
          "trace captures actual agent and nested tool path");
    check(modelItemIds.size() == requestRawBodies.size(), "every model request has a detail id");
    for (int i = 0; i < modelItemIds.size(); ++i) {
        const QJsonObject detail = core.modelCallDetail(modelItemIds[i]);
        check(!detail.isEmpty() && detail.value("turnPrompt") == "inspect then answer"
                  && detail.value("providerKind") == "openai"
                  && detail.value("systemPrompt").toString().contains("UNIQUE_PROJECT_RULE_FOR_MODEL_DETAIL")
                  && !detail.value("endpoint").toString().contains("TEST_SECRET")
                  && !QString::fromUtf8(QJsonDocument(detail).toJson()).contains("TEST_SECRET"),
              "model call detail has prompt and sanitized endpoint without credentials");
        check(detail.value("requestBodyText").toString().toUtf8() == requestRawBodies[i],
              "model call detail is the exact submitted UTF-8 body");
        check(detail.value("systemPrompt") == requestBodies[i].value("messages").toArray().first().toObject().value("content"),
              "shown system prompt matches provider request");
    }
    check(core.modelCallDetail(modelItemIds[1]).value("latestInputRole") == "tool"
              && core.modelCallDetail(modelItemIds[1]).value("latestInput").toString().contains("source text"),
          "tool result is labeled separately from original turn task");
    check(core.modelCallDetail(modelItemIds[2]).value("latestInputRole") == "user"
              && core.modelCallDetail(modelItemIds[2]).value("latestInput").toString().contains("exploration done"),
          "inter-agent handoff is labeled separately from original turn task");
    QString pagedBody;
    int bodyOffset = 0;
    do {
        const QJsonObject page = core.modelCallDetail(modelItemIds[0], bodyOffset, 31);
        check(page.value("bodyOffset").toInt() == bodyOffset, "body page offset");
        pagedBody += page.value("requestBodyText").toString();
        bodyOffset = page.value("bodyNextOffset").toInt();
        if (!page.value("hasMore").toBool()) break;
        check(bodyOffset > 0, "body paging progresses");
    } while (true);
    check(pagedBody.toUtf8() == requestRawBodies[0], "body pagination reconstructs exact request");
    check(core.modelCallDetail("historical-item-without-detail").isEmpty(), "old history has no synthetic detail");

    QJsonObject noTools = core.workflow(projectId);
    QJsonArray noToolNodes = noTools.value("nodes").toArray();
    noToolNodes.replace(1, agentNode("agent-1", "无工具智能体", explorerProvider, "只输出文字", false, 300));
    noToolNodes.removeAt(2);
    noTools.insert("nodes", noToolNodes);
    noTools.insert("edges", QJsonArray{QJsonObject{{"from", "start"}, {"to", "agent-1"}},
                                     QJsonObject{{"from", "agent-1"}, {"to", "end"}}});
    check(core.saveWorkflow(projectId, noTools, 2).value("revision").toInt() == 3, "save no-tools workflow");
    const QString failedSession = core.addSession(projectId, "forbidden tool", explorerProvider);
    finished = false; succeeded = true;
    check(core.start(failedSession, "do not call tools"), "start no-tools turn");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && !succeeded && requests == 4, "unexpected tool call failed");
    bool agentFailed = false, forbiddenToolExecuted = false;
    for (const wb::StoredEvent &event : core.events(failedSession)) {
        if (event.type == "agent.failed") agentFailed = event.data.value("status") == "failed";
        if (event.type == "item.started" && event.data.value("name") == "read_file") forbiddenToolExecuted = true;
    }
    check(agentFailed && !forbiddenToolExecuted, "disabled tools cannot run");

    QJsonObject gateWorkflow = core.workflow(projectId);
    QJsonArray gateNodes = gateWorkflow.value("nodes").toArray();
    QJsonObject gateAgent = gateNodes.at(1).toObject();
    gateAgent.insert("tools", true);
    gateNodes.replace(1, gateAgent);
    gateWorkflow.insert("nodes", gateNodes);
    check(core.saveWorkflow(projectId, gateWorkflow, 3).value("revision").toInt() == 4,
          "restore tools for gate trace");
    const QString gateSession = core.addSession(projectId, "gate trace", explorerProvider);
    bool gatePrompted = false;
    const auto gateConnection = QObject::connect(&core, &wb::Workbench::approvalRequired, &loop, [&]() {
        if (core.activeSessionId() != gateSession) return;
        gatePrompted = true;
        QTimer::singleShot(0, &core, [&core]() { core.approve(false); });
    });
    finished = false; succeeded = false;
    check(core.start(gateSession, "show approval gate"), "start approval gate turn");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    QObject::disconnect(gateConnection);
    check(finished && succeeded && gatePrompted && requests == 6, "approval gate turn completed");
    bool gateRequested = false, gateResolved = false;
    for (const wb::StoredEvent &event : core.events(gateSession)) {
        if (event.data.value("itemId") != "gate-command") continue;
        if (event.type == "gate.requested")
            gateRequested = event.data.value("kind") == "approval"
                            && event.data.value("status") == "waiting"
                            && event.data.value("agentId") == "agent-1";
        if (event.type == "gate.resolved")
            gateResolved = event.data.value("kind") == "approval"
                           && event.data.value("status") == "declined";
    }
    check(gateRequested && gateResolved, "approval node has paired persisted gate events");

    const QString noOpSession = core.addSession(projectId, "unchanged file", explorerProvider);
    bool noOpPrompted = false;
    const auto noOpConnection = QObject::connect(&core, &wb::Workbench::approvalRequired, &loop, [&]() {
        if (core.activeSessionId() == noOpSession) noOpPrompted = true;
    });
    finished = false; succeeded = false;
    check(core.start(noOpSession, "leave existing file unchanged"), "start unchanged-file turn");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    QObject::disconnect(noOpConnection);
    check(finished && succeeded && requests == 8 && !noOpPrompted,
          "unchanged file does not ask for approval");
    bool unchanged = false, noOpGate = false;
    for (const wb::StoredEvent &event : core.events(noOpSession)) {
        if (event.data.value("itemId") != "noop-write") continue;
        if (event.type == "item.completed") unchanged = event.data.value("unchanged").toBool();
        if (event.type == "gate.requested") noOpGate = true;
    }
    check(unchanged && !noOpGate, "unchanged file completes without approval gate");

    const QString questionSession = core.addSession(projectId, "question trace", explorerProvider);
    bool questionPrompted = false;
    const auto questionConnection = QObject::connect(&core, &wb::Workbench::approvalRequired, &loop, [&]() {
        if (core.activeSessionId() != questionSession) return;
        questionPrompted = true;
        QTimer::singleShot(0, &core, [&core]() { core.answerQuestion({{"answer", "yes"}}); });
    });
    finished = false; succeeded = false;
    check(core.start(questionSession, "ask before continuing"), "start question gate turn");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    QObject::disconnect(questionConnection);
    check(finished && succeeded && questionPrompted && requests == 10, "question gate turn completed");
    bool questionRequested = false, questionAnswered = false;
    for (const wb::StoredEvent &event : core.events(questionSession)) {
        if (event.data.value("itemId") != "gate-question") continue;
        if (event.type == "gate.requested")
            questionRequested = event.data.value("kind") == "question"
                                && event.data.value("status") == "waiting";
        if (event.type == "gate.resolved")
            questionAnswered = event.data.value("kind") == "question"
                               && event.data.value("status") == "answered";
    }
    check(questionRequested && questionAnswered, "question node has paired persisted gate events");

    QJsonObject inheritedWorkflow = core.workflow(projectId);
    QJsonArray inheritedNodes = inheritedWorkflow.value("nodes").toArray();
    QJsonObject inheritedAgent = inheritedNodes.at(1).toObject();
    inheritedAgent.insert("providerId", "");
    inheritedNodes.replace(1, inheritedAgent);
    inheritedWorkflow.insert("nodes", inheritedNodes);
    check(core.saveWorkflow(projectId, inheritedWorkflow, 4).value("revision").toInt() == 5,
          "inherit selected provider for protocol detail checks");

    const struct { const char *kind; const char *model; const char *answer; } otherProtocols[] = {
        {"anthropic", "anthropic-model", "anthropic detail"},
        {"ollama", "ollama-model", "ollama detail"}
    };
    QVector<QString> otherItemIds;
    for (const auto &protocol : otherProtocols) {
        const QString providerId = core.saveProvider({{}, protocol.kind, protocol.kind, url,
                                                       protocol.model, {}});
        check(!providerId.isEmpty(), "save other provider protocol");
        core.setTemporaryKey(providerId, "TEST_SECRET");
        const QString protocolSession = core.addSession(projectId, protocol.kind, providerId);
        check(!protocolSession.isEmpty(), "other protocol session");
        finished = false; succeeded = false;
        const int requestIndex = requestRawBodies.size();
        check(core.start(protocolSession, "protocol request detail"), "start other protocol turn");
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        check(finished && succeeded && requestRawBodies.size() == requestIndex + 1,
              "other protocol turn completed");
        QString assistantId;
        bool responseRecorded = false;
        for (const wb::StoredEvent &event : core.events(protocolSession)) {
            if (event.type == "item.started" && event.data.value("type") == "assistant")
                assistantId = event.data.value("itemId").toString();
            if (event.type == "item.completed" && event.data.value("type") == "assistant")
                responseRecorded = event.data.value("text") == protocol.answer;
        }
        check(!assistantId.isEmpty() && responseRecorded, "other protocol response trace");
        otherItemIds.push_back(assistantId);
        const QJsonObject detail = core.modelCallDetail(assistantId);
        check(detail.value("providerKind") == protocol.kind
                  && detail.value("turnPrompt") == "protocol request detail"
                  && detail.value("requestBodyText").toString().toUtf8() == requestRawBodies[requestIndex]
                  && detail.value("systemPrompt").toString().contains("UNIQUE_PROJECT_RULE_FOR_MODEL_DETAIL")
                  && !detail.value("endpoint").toString().contains("TEST_SECRET"),
              "other protocol exact request snapshot and safe metadata");
        const QJsonObject submitted = requestBodies[requestIndex];
        if (QString::fromLatin1(protocol.kind) == "anthropic")
            check(submitted.value("system") == detail.value("systemPrompt"),
                  "Anthropic top-level system prompt matches detail");
        else
            check(submitted.value("messages").toArray().first().toObject().value("content")
                      == detail.value("systemPrompt"),
                  "Ollama system message matches detail");
    }

    const QString routedSession = core.addSession(projectId, "routed", explorerProvider);
    const QString routedTask = QStringLiteral("请按照刚才的约定把结果给我。");
    auto draft=wb::directWorkflow();
    auto nodes=draft.value("nodes").toArray();
    nodes.replace(1,QJsonObject{{"id","router"},{"type","condition"},{"name","理解请求"},{"x",200},{"y",90},
                                {"prompt","区分直接交付和定时处理"},{"providerId",explorerProvider}});
    nodes.insert(2,agentNode("agent-1","探索",explorerProvider,"NEXT_BRANCH_INSTRUCTION",true,350));
    auto explorer=nodes.at(2).toObject();
    explorer.insert("capabilityIds",QJsonArray{"read_file"});
    nodes.replace(2,explorer);
    nodes.insert(3,agentNode("agent-2","交付",deliveryProvider,"FIRST_BRANCH_INSTRUCTION",false,420));
    draft.insert("nodes",nodes);
    QJsonArray edges{
        QJsonObject{{"from","start"},{"to","router"}},
        QJsonObject{{"from","router"},{"to","agent-2"},{"port","delivery"},{"label","答复用户"},{"trigger","chat"}},
        QJsonObject{{"from","router"},{"to","agent-1"},{"port","nightly"},{"label","定时处理"},{"trigger","schedule"}},
        QJsonObject{{"from","agent-1"},{"to","end"}},QJsonObject{{"from","agent-2"},{"to","end"}}};
    draft.insert("edges",edges);
    const int previousRequests = requests;
    const auto draftPreview = core.previewWorkflow(routedTask, "chat", projectId, draft);
    check(!draftPreview.contains("routeId") && draftPreview.value("requiresDecision").toBool()
              && draftPreview == core.previewWorkflow("不要查资料，请写代码", "chat", projectId, draft)
              && draftPreview.value("agents").toArray().size() == 2
              && core.events(routedSession).isEmpty() && requests == previousRequests,
          "static preview reports candidates without predicting intent or calling a model");
    const auto published = core.saveGlobalWorkflow(draft, draft.value("revision").toInt());
    const auto preview = core.previewWorkflow(routedTask, "chat", projectId);
    check(!published.isEmpty() && preview.value("agents") == draftPreview.value("agents"),
          "published and draft previews select the same agents");
    finished = false; succeeded = false;
    check(core.start(routedSession, routedTask), "start routed turn");
    const QString routedTurn = core.activeTurnId();
    draft = published;
    auto manual=edges.at(1).toObject(), nightly=edges.at(2).toObject();
    manual.insert("to","agent-1"); nightly.insert("to","agent-2");
    edges.replace(1,manual);edges.replace(2,nightly);
    draft.insert("edges",edges);
    check(!core.saveGlobalWorkflow(draft, published.value("revision").toInt()).isEmpty(),
          "publish next branch while the old request is active");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && succeeded && requests == previousRequests + 2
              && requestBodies.last().value("model") == "future-delivery-model"
              && requestBodies.last().value("tools").toArray().isEmpty()
              && requestBodies.last().value("messages").toArray().first().toObject()
                     .value("content").toString().contains("FIRST_BRANCH_INSTRUCTION"),
          "only the selected agent runs, with its own model, tools and frozen branch prompt");

    finished = false; succeeded = false;
    check(core.start(routedSession, routedTask), "start next turn with updated branch");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    const auto nextBody = requestBodies.last();
    const auto nextTools = nextBody.value("tools").toArray();
    const auto nextSystem = nextBody.value("messages").toArray().first().toObject().value("content").toString();
    check(finished && succeeded && requests == previousRequests + 4 && nextBody.value("model") == "explorer-model"
              && nextTools.size() == 1 && nextTools.first().toObject().value("function").toObject().value("name") == "read_file"
              && nextSystem.contains("NEXT_BRANCH_INSTRUCTION") && !nextSystem.contains("FIRST_BRANCH_INSTRUCTION"),
          "next turn uses the changed branch, provider and tool allowlist");
    int startedAgents = 0;
    bool recordedRoute = false, recordedPath = false, recordedDefinition = false;
    for (const auto &event : core.events(routedSession, 0, 500, routedTurn)) {
        if (event.type=="workflow.route") recordedRoute=event.data.value("routeId")=="delivery"
            && event.data.value("reason")=="交付用户需要的结果" && event.data.value("to")=="agent-2";
        if (event.type == "execution_flow.snapshot")
            recordedDefinition = event.data.value("definition").toObject().value("agentWorkflow") == published;
        if (event.type == "workflow.snapshot") {
            const auto path = event.data.value("definition").toObject();
            const auto nodes = path.value("nodes").toArray();
            recordedPath=nodes.size()==5 && path.value("edges").toArray().at(1).toObject().value("to")=="agent-2";
        }
        if (event.type == "agent.started" && event.data.value("nodeType")=="agent") {
            ++startedAgents;
            check(event.data.value("agentId") == "agent-2" && event.data.value("capabilityIds") == QJsonArray{},
                  "historical agent event records the selected agent and its empty tool set");
        }
    }
    check(recordedRoute && recordedPath && recordedDefinition && startedAgents == 1,
          "replay retains original preview, executed path and full definition after edits and a later turn");

    wb::Schedule schedule;
    schedule.name = "nightly";
    schedule.projectId = projectId;
    schedule.sourceSessionId = routedSession;
    schedule.prompt = routedTask;
    schedule.providerId = explorerProvider;
    schedule.intervalMinutes = 60;
    const auto scheduleId = core.addSchedule(schedule);
    check(!scheduleId.isEmpty(), "create routed schedule");
    finished = false; succeeded = false;
    const auto scheduleSession = core.startSchedule(scheduleId, true, true);
    check(!scheduleSession.isEmpty(), "start routed schedule");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    bool scheduled = false;
    for (const auto &event : core.events(scheduleSession)) {
        if (event.type == "workflow.route")
            scheduled = event.data.value("trigger") == "schedule" && event.data.value("routeId") == "nightly";
    }
    check(finished && succeeded && scheduled && requests == previousRequests + 6
              && requestBodies.last().value("model") == "future-delivery-model"
              && requestBodies.last().value("messages").toArray().first().toObject()
                     .value("content").toString().contains("FIRST_BRANCH_INSTRUCTION"),
          "scheduled runs dispatch the same text through their own branch and provider");

    const QString cancelledSession = core.addSession(projectId, "cancel", explorerProvider);
    check(core.start(cancelledSession, "cancel before response"), "start cancellable turn");
    core.cancel();
    bool interrupted = false;
    for (const wb::StoredEvent &event : core.events(cancelledSession))
        if (event.type == "agent.failed" && event.data.value("status") == "interrupted") interrupted = true;
    check(interrupted && !core.busy(), "cancellation closes active agent trace");
    check(core.deleteSession(sessionId) && core.modelCallDetail(modelItemIds[0]).isEmpty(),
          "deleting a session removes its model call snapshots");
    check(core.deleteProject(projectId) && core.modelCallDetail(otherItemIds[0]).isEmpty(),
          "deleting a project removes remaining model call snapshots");
    return 0;
}
