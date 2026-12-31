#include <rpc_client.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <functional>

namespace {
void check(bool condition, const char *message) {
    if (!condition) qFatal("%s", message);
}

bool waitUntil(const std::function<bool()> &ready, int timeoutMs = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(5);
    }
    return ready();
}

void sendModelResponse(QTcpSocket *socket, const QJsonObject &payload) {
    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->flush();
    socket->disconnectFromHost();
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temporary data directory");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "temporary project");

    QTcpServer model;
    check(model.listen(QHostAddress::LocalHost), "mock model port");
    QTcpSocket *heldA = nullptr;
    int bRequests = 0;
    QObject::connect(&model, &QTcpServer::newConnection, &model, [&]() {
        auto *socket = model.nextPendingConnection();
        auto *buffer = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer]() {
            *buffer += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = buffer->indexOf("\r\n\r\n");
            if (split < 0) return;
            int contentLength = 0;
            for (const QByteArray &line : buffer->left(split).split('\n'))
                if (line.toLower().startsWith("content-length:"))
                    contentLength = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < split + 4 + contentLength) return;
            socket->setProperty("answered", true);
            const QByteArray requestBody = buffer->mid(split + 4, contentLength);
            if (requestBody.contains("hold task A")) {
                heldA = socket;
                return;
            }
            check(requestBody.contains("write task B"), "request belongs to session B");
            ++bRequests;
            if (bRequests == 1) {
                const QJsonObject function{{"name", "run_command"},
                    {"arguments", "{\"command\":\"echo B ready\"}"}};
                const QJsonObject tool{{"id", "command-b"}, {"type", "function"}, {"function", function}};
                const QJsonObject message{{"role", "assistant"}, {"tool_calls", QJsonArray{tool}}};
                sendModelResponse(socket, {{"choices", QJsonArray{QJsonObject{{"message", message}}}}});
            } else if (bRequests == 2) {
                const QJsonObject function{{"name", "write_file"},
                    {"arguments", "{\"path\":\"b.txt\",\"content\":\"B wrote\"}"}};
                const QJsonObject tool{{"id", "write-b"}, {"type", "function"}, {"function", function}};
                const QJsonObject message{{"role", "assistant"}, {"tool_calls", QJsonArray{tool}}};
                sendModelResponse(socket, {{"choices", QJsonArray{QJsonObject{{"message", message}}}}});
            } else {
                const QJsonObject message{{"role", "assistant"}, {"content", "B complete"}};
                sendModelResponse(socket, {{"choices", QJsonArray{QJsonObject{{"message", message}}}}});
            }
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [&, socket, buffer]() {
            if (heldA == socket) heldA = nullptr;
            delete buffer;
            socket->deleteLater();
        });
    });

    RpcClient client;
    check(client.startOwned(temp.path() + "/data"), "start headless backend");
    const QString projectId = client.call("addProject", {{"path", projectPath}}).value("result").toString();
    const auto direct = client.call("getDefaultWorkflow", {{"preset","direct"}}).value("result").toObject();
    check(client.call("saveGlobalWorkflow", {{"definition", direct}, {"expectedRevision",0}}).value("ok").toBool(),
          "use direct workflow for scripted tool fixture");
    const QString providerId = client.call("saveProvider", {{"provider", QJsonObject{
        {"name", "Multi task mock"}, {"kind", "openai"},
        {"url", "http://127.0.0.1:" + QString::number(model.serverPort()) + "/v1"},
        {"model", "mock"}}}}).value("result").toString();
    const QString sessionA = client.call("addSession", {{"projectId", projectId},
        {"title", "A"}, {"providerId", providerId}}).value("result").toString();
    const QString sessionB = client.call("addSession", {{"projectId", projectId},
        {"title", "B"}, {"providerId", providerId}}).value("result").toString();
    check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionA.isEmpty() && !sessionB.isEmpty(),
          "create two sessions in one project");

    bool approvalB = false, completeA = false, completeB = false;
    bool finishedA = false, finishedB = false;
    QString turnA, turnB;
    QObject::connect(&client, &RpcClient::eventReceived, &app, [&](const QString &name, const QJsonObject &event) {
        const QString sid = event.value("sessionId").toString();
        if (name == "approval" && sid == sessionB && event.value("name") == "run_command") approvalB = true;
        if (name == "turnCompleted" && sid == sessionA && event.value("turnId") == turnA)
            completeA = event.value("status") == "interrupted";
        if (name == "turnCompleted" && sid == sessionB && event.value("turnId") == turnB)
            completeB = event.value("status") == "completed";
        if (name == "finished" && sid == sessionA && event.value("turnId") == turnA) finishedA = true;
        if (name == "finished" && sid == sessionB && event.value("turnId") == turnB) finishedB = true;
    });

    const QJsonObject startedA = client.call("start", {{"sessionId", sessionA},
        {"prompt", "hold task A"}, {"providerId", providerId}});
    turnA = startedA.value("result").toObject().value("turnId").toString();
    check(startedA.value("ok").toBool() && !turnA.isEmpty(), "start task A");
    check(waitUntil([&]() { return heldA != nullptr; }), "task A request held open");

    const QJsonObject startedB = client.call("start", {{"sessionId", sessionB},
        {"prompt", "write task B"}, {"providerId", providerId}});
    turnB = startedB.value("result").toObject().value("turnId").toString();
    check(startedB.value("ok").toBool() && !turnB.isEmpty() && turnA != turnB,
          "start task B concurrently in same project");
    check(waitUntil([&]() { return approvalB; }), "task B reaches its own approval while A runs");
    const QJsonArray tasks = client.call("activeTasks").value("result").toArray();
    check(tasks.size() == 2, "two active tasks visible together");
    const QJsonObject ambiguous = client.call("active").value("result").toObject();
    check(ambiguous.value("multiTask").toBool() && ambiguous.value("count").toInt() == 2,
          "unscoped active status reports multiple tasks");
    const QJsonObject activeB = client.call("active", {{"sessionId", sessionB}}).value("result").toObject();
    check(activeB.value("busy").toBool() && activeB.value("turnId") == turnB
              && activeB.value("pending").toObject().value("name") == "run_command",
          "session scoped active reports task B command approval");
    check(!client.call("start", {{"sessionId", sessionB}, {"prompt", "duplicate"}}).value("ok").toBool(),
          "second turn in the same session is rejected");
    check(!client.call("approve", {{"turnId", turnA}, {"accepted", true}}).value("ok").toBool(),
          "approval cannot cross to another task");
    check(client.call("approve", {{"turnId", turnB}, {"accepted", true}}).value("ok").toBool(),
          "task B approval is routed by turn ID");
    check(waitUntil([&]() { return completeB && finishedB; }), "task B completes while A is still running");
    check(client.call("active", {{"sessionId", sessionA}}).value("result").toObject().value("busy").toBool()
              && !client.call("active", {{"sessionId", sessionB}}).value("result").toObject().value("busy").toBool(),
          "task B completion does not stop task A");
    QFile written(projectPath + "/b.txt");
    check(written.open(QIODevice::ReadOnly) && written.readAll() == "B wrote", "task B wrote in-project file after command approval");

    check(client.call("interrupt", {{"turnId", turnA}}).value("ok").toBool(),
          "interrupt targets only task A");
    check(waitUntil([&]() { return completeA && finishedA; }), "task A records interruption");
    check(client.call("activeTasks").value("result").toArray().isEmpty(), "no active tasks after scoped completion");
    const QJsonArray turnsA = client.call("turns", {{"sessionId", sessionA}}).value("result").toArray();
    const QJsonArray turnsB = client.call("turns", {{"sessionId", sessionB}}).value("result").toArray();
    check(turnsA.size() == 1 && turnsA.first().toObject().value("status") == "interrupted"
              && turnsB.size() == 1 && turnsB.first().toObject().value("status") == "completed",
          "independent task outcomes are persisted");
    return 0;
}
