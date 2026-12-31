#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const QString &reason) {
    if (condition) return;
    std::fprintf(stderr, "workflow-graph: %s\n", qPrintable(reason));
    std::exit(1);
}

QString choose(const QString &port) {
    return QString::fromUtf8(QJsonDocument(QJsonObject{
        {"port", port}, {"reason", "fixture-decision-" + port}
    }).toJson(QJsonDocument::Compact));
}

// The server only supplies model messages. Request construction, routing, handoff,
// storage and model response parsing all run through the real Workbench.
struct LocalModel {
    QTcpServer server;
    QStringList replies;
    QVector<QJsonObject> requests;

    LocalModel() {
        check(server.listen(QHostAddress::LocalHost), "listen on loopback");
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this,socket,bytes=QByteArray{}]() mutable {
                bytes += socket->readAll();
                const auto split = bytes.indexOf("\r\n\r\n");
                if (split < 0) return;
                int length = -1;
                for (const auto &line : bytes.left(split).split('\n'))
                    if (line.toLower().startsWith("content-length:"))
                        length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
                check(length > 0, "model request must have a body");
                if (bytes.size() < split + 4 + length) return;
                check(!replies.isEmpty(), "unexpected model invocation");
                requests.append(QJsonDocument::fromJson(bytes.mid(split+4,length)).object());
                const QJsonObject message{{"role","assistant"},{"content",replies.takeFirst()}};
                const QJsonObject body{{"choices",QJsonArray{QJsonObject{{"message",message}}}},
                                       {"usage",QJsonObject{{"prompt_tokens",10},{"completion_tokens",2}}}};
                const auto payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(payload.size()) + "\r\n\r\n" + payload);
                socket->disconnectFromHost();
            });
        });
    }

    QString lastInput(int index) const {
        const auto messages = requests.at(index).value("messages").toArray();
        check(!messages.isEmpty(), "missing messages");
        return messages.last().toObject().value("content").toString();
    }
};

QVector<QJsonObject> transitions(const wb::Workbench &core, const QString &session, const QString &node) {
    QVector<QJsonObject> result;
    for (const auto &event : core.events(session))
        if (event.type == "workflow.transition" && event.data.value("nodeId") == node)
            result.append(event.data);
    return result;
}

void checkAnswer(const wb::Workbench &core, const QString &session, const QString &answer) {
    QStringList visible;
    for (const auto &message : core.messages(session)) {
        check(!message.content.contains("fixture-decision-"), "decision JSON leaked into stored conversation");
        if (message.role == "assistant" && !message.meta.value("workflow_internal").toBool())
            visible.append(message.content);
    }
    check(visible == (answer.isEmpty() ? QStringList{} : QStringList{answer}), "wrong visible answer");
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir temp;
    check(temp.isValid() && QDir().mkpath(temp.filePath("project")), "create temporary workspace");
    LocalModel model;
    wb::Workbench core;
    check(core.open(temp.filePath("data")), core.lastError());
    const QString project = core.addProject(temp.filePath("project"));
    const QString endpoint = QString("http://127.0.0.1:%1/v1").arg(model.server.serverPort());
    const QString provider = core.saveProvider({{}, "Local", "openai", endpoint, "graph-fixture", {}});
    check(!project.isEmpty() && !provider.isEmpty(), "setup project and local model");
    const QString task = "不要搜索或修改代码，请理解我的真实需求。";

    const auto run = [&](QStringList replies, bool success = true) {
        model.requests.clear();
        model.replies = replies;
        const auto session = core.addSession(project,"graph",provider);
        check(!session.isEmpty(), "create isolated session");
        QEventLoop wait;
        bool done = false;
        QObject::connect(&core, &wb::Workbench::turnFinished, &wait, [&](bool ok, const QString &reason) {
            check(ok == success, "unexpected turn outcome: " + reason);
            done = true;
            wait.quit();
        });
        QTimer::singleShot(12000,&wait,&QEventLoop::quit);
        check(core.start(session,task), core.lastError());
        if (!done) wait.exec();
        check(done && model.replies.isEmpty() && model.requests.size() == replies.size(), "turn timeout or wrong number of calls");
        check(core.turns(session).size() == 1, "one turn per graph execution");
        for (int i=0; i<replies.size(); ++i)
            if (replies.at(i).contains("fixture-decision-"))
                check(model.requests.at(i).value("tools").toArray().isEmpty(), "decision models cannot use tools");
        return session;
    };

    const auto knowledge = run({choose("knowledge"),"source report"});
    const auto general = run({choose("fallback"),"direct answer"});
    checkAnswer(core,knowledge,"source report");
    checkAnswer(core,general,"direct answer");
    const auto knowledgeEdges = transitions(core,knowledge,"intent");
    const auto generalEdges = transitions(core,general,"intent");
    check(knowledgeEdges.size() == 1 && knowledgeEdges.first().value("to") == "researcher"
          && generalEdges.size() == 1 && generalEdges.first().value("to") == "general"
          && transitions(core,general,"researcher").isEmpty() && transitions(core,knowledge,"general").isEmpty(),
          "identical text follows the chosen model port, not words in the task");

    const auto rejected = run({choose("unconnected")},false);
    checkAnswer(core,rejected,{});
    check(transitions(core,rejected,"intent").isEmpty(), "invalid model port must stop before executing a branch");
    for (const auto &event : core.events(rejected))
        if (event.type == "agent.started")
            check(event.data.value("nodeType") == "condition", "invalid port started an action agent");

    auto graph = wb::defaultWorkflow();
    auto edges = graph.value("edges").toArray();
    for (int i=0; i<edges.size(); ++i) {
        auto edge = edges.at(i).toObject();
        if (edge.value("port") == "knowledge") edge.insert("to","general");
        else if (edge.value("port") == "fallback") edge.insert("to","researcher");
        edges.replace(i,edge);
    }
    graph.insert("edges",edges);
    check(!core.saveGlobalWorkflow(graph,0).isEmpty(), core.lastError());
    const auto rewired = run({choose("knowledge"),"moved"});
    const auto changed = transitions(core,rewired,"intent");
    check(changed.size()==1 && changed.first().value("to")=="general"
          && !transitions(core,rewired,"general").isEmpty()
          && transitions(core,knowledge,"intent")==knowledgeEdges, "rewire changes next execution only");

    check(!core.saveGlobalWorkflow(wb::loopWorkflow(),1).isEmpty(), core.lastError());
    const auto normal = run({"draft-A",choose("body"),"improved-A",choose("exit")});
    checkAnswer(core,normal,"improved-A");
    const auto path = transitions(core,normal,"review");
    check(path.size()==2 && path[0].value("port")=="body" && path[0].value("to")=="improve"
          && path[0].value("iteration").toInt()==1 && path[0].value("agentId")=="review"
          && path[1].value("agentId")=="review@2" && path[1].value("visit").toInt()==2
          && path[1].value("port")=="exit" && path[1].value("to")=="end"
          && path[1].value("iteration").toInt()==1 && !path[1].value("forced").toBool(true),
          "both model decisions and visit IDs persisted");
    check(model.lastInput(1).contains("draft-A") && model.lastInput(3).contains("improved-A"),
          "loop decision sees latest agent result");
    check(!QJsonDocument(model.requests.at(2)).toJson().contains("fixture-decision-"),
          "action agent receives no internal router JSON");

    const auto forced = run({"draft-B",choose("body"),"B1",choose("body"),"B2",choose("body"),"B3"});
    checkAnswer(core,forced,"B3");
    const auto limit = transitions(core,forced,"review");
    check(limit.size()==4 && limit.last().value("port")=="exit" && limit.last().value("forced").toBool()
          && limit.last().value("iteration").toInt()==3 && limit.last().value("visit").toInt()==4
          && limit.last().value("agentId")=="review@4" && !limit.last().value("reason").toString().isEmpty(),
          "configured loop limit forces exit without a fourth decision request");
    const auto improvements = transitions(core,forced,"improve");
    check(improvements.size()==3 && improvements[2].value("agentId")=="improve@3",
          "loop body retains separate execution IDs");

    model.requests.clear();
    model.replies = QStringList{choose("fallback")};
    const auto before = core.events(forced).size();
    QEventLoop wait;
    QJsonObject result;
    QObject::connect(&core,&wb::Workbench::workflowDecisionTest,&wait,[&](const QJsonObject &reply) {
        result = reply;
        wait.quit();
    });
    QTimer::singleShot(12000,&wait,&QEventLoop::quit);
    const auto testId = core.testWorkflowDecision({{"definition",graph},{"nodeId","intent"},
                                                  {"prompt",task},{"providerId",provider}});
    check(!testId.isEmpty(),core.lastError());
    if (result.isEmpty()) wait.exec();
    check(result.value("testId")==testId && result.value("ok").toBool() && result.value("to")=="researcher"
          && model.requests.size()==1 && model.requests.first().value("tools").toArray().isEmpty()
          && core.events(forced).size()==before && !core.busy(), "trial uses draft edges only and starts no actions");
    return 0;
}
