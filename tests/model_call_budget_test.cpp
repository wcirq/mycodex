#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

QByteArray toolReply(int requestNumber) {
    const QJsonObject call{{"id", QStringLiteral("list-%1").arg(requestNumber)},
                           {"type", "function"},
                           {"function", QJsonObject{{"name", "list_files"}, {"arguments", "{}"}}}};
    const QJsonObject message{{"role", "assistant"}, {"content", "检查目录"},
                              {"tool_calls", QJsonArray{call}}};
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}},
                                     {"usage", QJsonObject{{"prompt_tokens", 4}, {"completion_tokens", 2}}}})
        .toJson(QJsonDocument::Compact);
}

QByteArray finalReply() {
    return R"({"choices":[{"message":{"role":"assistant","content":"已完成"}}],"usage":{"prompt_tokens":4,"completion_tokens":2}})";
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    const QString dataPath = temp.path() + "/data";
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "project directory");

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock model server");
    int requests = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        auto *socket = server.nextPendingConnection();
        auto *buffer = new QByteArray;
        auto *answered = new bool(false);
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer, answered]() {
            if (*answered) return;
            *buffer += socket->readAll();
            const int separator = buffer->indexOf("\r\n\r\n");
            if (separator < 0) return;
            int length = 0;
            for (const QByteArray &header : buffer->left(separator).split('\n'))
                if (header.toLower().startsWith("content-length:"))
                    length = header.mid(header.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < separator + 4 + length) return;
            *answered = true;
            ++requests;
            const QByteArray body = requests <= 40 ? toolReply(requests) : finalReply();
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->flush();
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer, answered]() {
            delete buffer; delete answered; socket->deleteLater();
        });
    });

    wb::Workbench core;
    check(core.open(dataPath), "open workbench");
    check(core.modelCallCheckpoint() == 0, "fixed checkpoint disabled");
    check(!core.setModelCallCheckpoint(40), "cannot restore fixed checkpoint");
    const QString projectId = core.addProject(projectPath);
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    check(!projectId.isEmpty(), "create project");
    const QString providerId = core.saveProvider({{}, "Mock", "openai",
                                                  "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1",
                                                  "mock", {}});
    check(!providerId.isEmpty(), "create provider");
    const QString sessionId = core.addSession(projectId, "model budget", providerId);
    check(!sessionId.isEmpty(), "create session");

    int budgetGates = 0;
    bool completed = false;
    QEventLoop completedLoop;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &completedLoop, [&]() {
        if (core.pending().name == "model_budget") ++budgetGates;
    });
    QObject::connect(&core, &wb::Workbench::turnFinished, &completedLoop,
                     [&](bool success, const QString &) { completed = success; completedLoop.quit(); });
    check(core.start(sessionId, "查看项目目录", providerId, true), "start turn");
    QTimer::singleShot(25000, &completedLoop, &QEventLoop::quit);
    completedLoop.exec();
    check(completed && requests == 41, "model decides to finish after more than 40 calls");
    check(budgetGates == 0, "no fixed call-count pause");
    check(!core.busy() && core.modelCallsUsed() == 0, "idle after completion");
    int reachedEvents = 0;
    for (const auto &event : core.events(sessionId, 0, 500)) {
        if (event.type == "turn.budgetReached") ++reachedEvents;
    }
    check(reachedEvents == 0, "no budget gate persisted");

    wb::Workbench reopened;
    check(reopened.open(dataPath), "reopen database");
    check(reopened.modelCallCheckpoint() == 0, "checkpoint disabled after reopen");
    return 0;
}
