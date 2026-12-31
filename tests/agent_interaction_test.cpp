#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

namespace {
void check(bool condition, const char *message) { if (!condition) qFatal("%s", message); }
QByteArray event(const QByteArray &json) { return "data: " + json + "\n\n"; }
QByteArray responseFor(int number) {
    QByteArray body;
    if (number == 1) {
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"question-1","function":{"name":"ask_user","arguments":"{\"question\":\"使用 A 方案吗？\",\"options\":[\"是\",\"否\"]}"}}]}}]})");
    } else {
        const QByteArray answer = number == 2 ? "已收到回答" : number == 3 ? "第一轮结果" : "已收到补充";
        body += event("{\"choices\":[{\"delta\":{\"content\":\"" + answer + "\"}}]}");
    }
    body += event(R"({"choices":[],"usage":{"prompt_tokens":3,"completion_tokens":2}})");
    body += "data: [DONE]\n\n";
    return body;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid() && QDir().mkpath(temp.path() + "/project"), "workspace");
    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock provider");
    int requests = 0;
    bool answerReachedModel = false;
    bool steerReachedModel = false;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        auto *socket = server.nextPendingConnection();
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
            const QByteArray requestBody = buffer->mid(split + 4, length);
            const QString normalizedRequest = QString::fromUtf8(QJsonDocument::fromJson(requestBody).toJson(QJsonDocument::Compact));
            ++requests;
            if (requests == 2) answerReachedModel = normalizedRequest.contains("question-1") && normalizedRequest.contains("是");
            if (requests == 4) steerReachedModel = normalizedRequest.contains("补充：检查边界");
            if (requests == 5) return; // A request still in flight when the user interrupts it.
            const QByteArray body = responseFor(requests);
            const QByteArray headers = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n";
            QTimer::singleShot(requests == 3 ? 80 : 0, socket, [socket, headers, body]() {
                socket->write(headers + body);
                socket->flush();
                socket->disconnectFromHost();
            });
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() { delete buffer; socket->deleteLater(); });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "open store");
    const QString project = core.addProject(temp.path() + "/project");
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const QString provider = core.saveProvider({{}, "Mock", "openai", "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1", "mock", {}});
    const QString session = core.addSession(project, "interactive", provider);
    check(!project.isEmpty() && !provider.isEmpty() && !session.isEmpty(), "create session");

    bool asked = false;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &core, [&]() {
        if (core.pending().name != "ask_user") return;
        asked = core.pending().target.contains("A 方案");
        check(core.answerQuestion({{"answer", "是"}}), "answer question");
    });
    QEventLoop loop;
    bool success = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool ok, const QString &) { success = ok; loop.quit(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(session, "先问我方案", provider), "question turn start");
    loop.exec();
    check(success && asked && requests == 2 && answerReachedModel, "question answer returned to model");

    success = false;
    check(core.start(session, "调查问题", provider), "steer turn start");
    QTimer::singleShot(10, &core, [&]() { check(core.steer(session, "补充：检查边界"), "steer active turn"); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(success && requests == 4 && steerReachedModel, "steer handled in the active turn");

    success = true;
    check(core.start(session, "等待中的任务", provider), "interrupt turn start");
    const QString interruptedTurnId = core.activeTurnId();
    QTimer::singleShot(20, &core, [&]() { core.cancel(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    const auto turns = core.turns(session);
    bool interruptedPersisted = false;
    for (const auto &turn : turns) if (turn.id == interruptedTurnId && turn.status == "interrupted") interruptedPersisted = true;
    check(!success && requests == 5 && interruptedPersisted, "interrupt persisted");
    return 0;
}
