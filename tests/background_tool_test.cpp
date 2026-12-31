#include <workbench/file_write_coordinator.hpp>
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

namespace {
void check(bool condition, const char *message) {
    if (!condition) { fprintf(stderr, "%s\n", message); exit(1); }
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid() && QDir().mkpath(temp.path() + "/project"), "workspace");
    const QString projectPath = temp.path() + "/project";
    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock provider");
    int requests = 0;
    bool schemaSeen = false;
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
                if (line.toLower().startsWith("content-length:"))
                    length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < split + 4 + length) return;
            socket->setProperty("answered", true);
            const auto request = QJsonDocument::fromJson(buffer->mid(split + 4, length)).object();
            ++requests;
            if (requests == 1) {
                for (const auto &value : request.value("tools").toArray()) {
                    if (value.toObject().value("function").toObject().value("name") == "start_background_job")
                        schemaSeen = true;
                }
            }
            const QByteArray body = requests == 1
                ? QByteArray(R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"job-call","type":"function","function":{"name":"start_background_job","arguments":"{\"title\":\"备份数据\",\"command\":\"echo backup\",\"timeout_ms\":7200000}"}}]}}]})")
                : QByteArray(R"({"choices":[{"message":{"role":"assistant","content":"后台任务正在运行。"}}]})");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->flush();
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() {
            delete buffer; socket->deleteLater();
        });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "store");
    const QString projectId = core.addProject(projectPath);
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const QString providerId = core.saveProvider({{}, "Mock", "openai",
        "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1", "mock", {}});
    const QString sessionId = core.addSession(projectId, "background job test", providerId);
    check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionId.isEmpty(), "session");
    wb::FileWriteCoordinator coordinator;
    core.setFileWriteCoordinator(&coordinator);
    wb::BackgroundJobRequest started;
    int starts = 0;
    core.setBackgroundJobStarter([&](const wb::BackgroundJobRequest &request, QString *) {
        started = request;
        ++starts;
        return QStringLiteral("job-123");
    });
    int approvals = 0;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &core, [&]() {
        const auto pending = core.pending();
        check(pending.name == "start_background_job", "background approval name");
        check(pending.title == QStringLiteral("备份数据") && pending.command == "echo backup"
              && pending.timeoutMs == 7200000, "reviewed details");
        ++approvals;
        check(core.approve(true), "approve background job");
    });
    QEventLoop loop;
    bool success = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool ok, const QString &) {
        success = ok; loop.quit();
    });
    check(core.start(sessionId, "请执行长时间备份", providerId), "start turn");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(success && requests == 2 && schemaSeen && approvals == 1 && starts == 1,
          "tool completed through model loop");
    check(started.projectPath == projectPath && started.sessionId == sessionId
          && !started.turnId.isEmpty() && started.itemId == "job-call"
          && started.title == QStringLiteral("备份数据") && started.command == "echo backup"
          && started.timeoutMs == 7200000, "callback arguments");
    bool resultSeen = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("name") == "start_background_job"
            && message.content.contains("job-123")) resultSeen = true;
    check(resultSeen, "job id persisted as tool result");
    wb::FileWriteCoordinator::Owner conflict;
    check(!coordinator.reserveFile(projectPath + "/data.txt", {"other", "other-turn", "edit"}, &conflict),
          "lease survives completed conversational turn");
    check(conflict.sessionId == sessionId && conflict.turnId == started.turnId
          && conflict.itemId == started.itemId, "lease belongs to job");
    coordinator.releaseCommand(projectPath, {started.sessionId, started.turnId, started.itemId});
    check(coordinator.reserveFile(projectPath + "/data.txt", {"other", "other-turn", "edit"}),
          "lease can be released when job exits");
    return 0;
}
