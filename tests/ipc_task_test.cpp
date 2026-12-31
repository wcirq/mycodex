#include "../apps/desktop/backend_client.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace {
void check(bool condition, const char *message) { if (!condition) { fprintf(stderr, "%s\n", message); exit(1); } }
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid() && QDir().mkpath(temp.path() + "/project"), "temporary project");
    QTcpServer mock;
    check(mock.listen(QHostAddress::LocalHost), "mock model listen");
    QObject::connect(&mock, &QTcpServer::newConnection, &mock, [&]() {
        auto *socket = mock.nextPendingConnection();
        auto *buffer = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, buffer]() {
            *buffer += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = buffer->indexOf("\r\n\r\n");
            if (split < 0) return;
            int length = 0;
            for (const QByteArray &line : buffer->left(split).split('\n'))
                if (line.toLower().startsWith("content-length:")) length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < split + 4 + length) return;
            socket->setProperty("answered", true);
            const QByteArray body = "data: {\"choices\":[{\"delta\":{\"content\":\"流式答复\"}}]}\n\n"
                                    "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":4,\"completion_tokens\":2}}\n\n"
                                    "data: [DONE]\n\n";
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->flush();
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() { delete buffer; socket->deleteLater(); });
    });

    QString sessionId;
    {
        BackendClient client;
        check(client.start(temp.path() + "/data"), "start backend");
        const QString projectId = client.call("addProject", {{"path", temp.path() + "/project"}}).value("result").toString();
        const auto direct = client.call("getDefaultWorkflow", {{"preset","direct"}}).value("result").toObject();
        check(client.call("saveGlobalWorkflow", {{"definition", direct}, {"expectedRevision",0}}).value("ok").toBool(),
              "use direct workflow for scripted tool fixture");
        const QString providerId = client.call("saveProvider", {{"provider", QJsonObject{
            {"name", "Mock"}, {"kind", "openai"},
            {"url", "http://127.0.0.1:" + QString::number(mock.serverPort()) + "/v1"}, {"model", "mock"}}}}).value("result").toString();
        sessionId = client.call("addSession", {{"projectId", projectId}, {"title", "IPC streaming"}, {"providerId", providerId}}).value("result").toString();
        check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionId.isEmpty(), "create task via RPC");

        QString turnId;
        QString assistantDelta;
        bool completed = false;
        QEventLoop loop;
        QObject::connect(&client, &BackendClient::eventReceived, &loop, [&](const QString &name, const QJsonObject &data) {
            if (data.value("sessionId").toString() != sessionId) return;
            if (name == "itemDelta" && data.value("type") == "assistant") assistantDelta += data.value("delta").toString();
            if (name == "turnCompleted") {
                completed = data.value("turnId") == turnId && data.value("status") == "completed";
                loop.quit();
            }
        });
        turnId = client.call("start", {{"sessionId", sessionId}, {"prompt", "回答问题"}, {"providerId", providerId}}).value("result").toObject().value("turnId").toString();
        check(!turnId.isEmpty(), "start returned turn ID");
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        check(completed && assistantDelta == "流式答复", "typed stream delivered across IPC");
        const auto turns = client.call("turns", {{"sessionId", sessionId}}).value("result").toArray();
        const auto events = client.call("events", {{"sessionId", sessionId}}).value("result").toArray();
        check(turns.size() == 1 && turns.first().toObject().value("status") == "completed" && events.size() >= 4,
              "turn and item history via RPC");
    }
    {
        BackendClient reopened;
        check(reopened.start(temp.path() + "/data"), "restart backend");
        const auto events = reopened.call("events", {{"sessionId", sessionId}}).value("result").toArray();
        const auto messages = reopened.call("messages", {{"sessionId", sessionId}}).value("result").toArray();
        check(events.size() >= 4 && messages.size() == 2, "task history survives backend restart");
    }
    return 0;
}
