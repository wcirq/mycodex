#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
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
void check(bool condition, const char *message) { if (!condition) { fprintf(stderr, "%s\n", message); exit(1); } }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp; check(temp.isValid(), "temp dir");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "project dir");
    QFile file(projectPath + "/sample.txt"); check(file.open(QIODevice::WriteOnly), "file open"); file.write("old"); file.close();

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock server listen");
    int requests = 0;
    QVector<QString> seenSystems;
    bool sawProbeAuthorization = false;
    bool sawProbeTools = false;
    wb::Workbench *activeCore = nullptr;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        auto *socket = server.nextPendingConnection();
        auto *buffer = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer]() {
            *buffer += socket->readAll();
            const int split = buffer->indexOf("\r\n\r\n");
            if (split < 0) return;
            const QByteArray headers = buffer->left(split);
            if (headers.toLower().contains("authorization: bearer test-secret")) sawProbeAuthorization = true;
            int length = 0;
            for (const QByteArray &line : headers.split('\n')) {
                if (line.toLower().startsWith("content-length:")) length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            }
            if (buffer->size() < split + 4 + length) return;
            ++requests;
            const QJsonObject requestBody = QJsonDocument::fromJson(buffer->mid(split + 4, length)).object();
            if (requests <= 5) seenSystems.push_back(requestBody.value("messages").toArray().first().toObject().value("content").toString());
            if (requests == 6) sawProbeTools = !requestBody.value("tools").toArray().isEmpty();
            if (requests == 2) {
                QFile before(projectPath + "/sample.txt");
                check(before.open(QIODevice::ReadOnly) && before.readAll() == "old", "file unchanged before write tool result");
                check(activeCore && activeCore->setBasePrompt("version B"), "edit prompt during turn");
            }
            QByteArray body;
            if (requests == 1)
                body = R"({"choices":[{"message":{"role":"assistant","content":"读取文件","tool_calls":[{"id":"read-1","type":"function","function":{"name":"read_file","arguments":"{\"path\":\"sample.txt\"}"}}]}}],"usage":{"prompt_tokens":10,"completion_tokens":5}})";
            else if (requests == 2)
                body = R"({"choices":[{"message":{"role":"assistant","content":"提出修改","tool_calls":[{"id":"write-1","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"sample.txt\",\"content\":\"new\"}"}}]}}],"usage":{"prompt_tokens":12,"completion_tokens":6}})";
            else if (requests == 4)
                body = R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"write-2","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"sample.txt\",\"content\":\"unattended\"}"}}]}}],"usage":{"prompt_tokens":7,"completion_tokens":2}})";
            else if (requests == 7)
                body = R"({"error":{"message":"invalid test key"}})";
            else
                body = R"({"choices":[{"message":{"role":"assistant","content":"已完成"}}],"usage":{"prompt_tokens":15,"completion_tokens":3}})";
            socket->write((requests == 7 ? QByteArray("HTTP/1.1 401 Unauthorized") : QByteArray("HTTP/1.1 200 OK")) + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->flush(); socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() { delete buffer; socket->deleteLater(); });
    });

    wb::Workbench core; activeCore = &core; check(core.open(temp.path() + "/data"), "database");
    const QString projectId = core.addProject(projectPath); check(!projectId.isEmpty(), "project");
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const auto providerId = core.saveProvider({{}, "Mock", "openai", "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1", "mock", {}});
    check(!providerId.isEmpty(), "provider");
    const QString sessionId = core.addSession(projectId, "test", providerId); check(!sessionId.isEmpty(), "session");
    check(core.setBasePrompt("version A"), "initial prompt");
    int approvals = 0;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &core, [&]() { ++approvals; });
    QEventLoop loop; bool completed = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool success, const QString &) { completed = success; loop.quit(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(sessionId, "修复示例文件", providerId), "start");
    loop.exec();
    if (!(completed && requests == 3 && approvals == 0)) fprintf(stderr, "agent loop: completed=%d requests=%d approvals=%d error=%s\n", completed, requests, approvals, qPrintable(core.lastError()));
    check(completed && requests == 3 && approvals == 0, "safe in-project edit needs no approval");
    check(seenSystems.size() == 3 && seenSystems[0].contains("version A")
              && seenSystems[1].contains("version A") && seenSystems[2].contains("version A")
              && !seenSystems[2].contains("version B"), "system prompt frozen for a turn");
    bool sawPromptHash = false;
    for (const auto &event : core.events(sessionId)) {
        const QString expectedHash = QString::fromLatin1(
            QCryptographicHash::hash(seenSystems[0].toUtf8(), QCryptographicHash::Sha256).toHex());
        if (event.type == "turn.started" && event.data.value("systemPromptSha256").toString() == expectedHash)
            sawPromptHash = true;
    }
    check(sawPromptHash, "system prompt fingerprint recorded");
    QFile after(projectPath + "/sample.txt"); check(after.open(QIODevice::ReadOnly), "after read");
    const auto actual = after.readAll();
    if (actual != "new") {
        fprintf(stderr, "actual file: %s\n", actual.constData());
        for (const auto &message : core.messages(sessionId)) fprintf(stderr, "message %s: %s\n", qPrintable(message.role), qPrintable(message.content));
    }
    check(actual == "new", "in-project write applied");
    const auto usage = core.usage(sessionId);
    check(usage.input == 37 && usage.output == 14 && usage.complete, "usage total");
    wb::Schedule schedule; schedule.projectId = projectId; schedule.sourceSessionId = sessionId;
    schedule.name = "nightly"; schedule.prompt = "检查文件"; schedule.providerId = providerId; schedule.intervalMinutes = 60;
    const QString scheduleId = core.addSchedule(schedule); check(!scheduleId.isEmpty(), "schedule created");
    completed = false;
    const QString runSessionId = core.startSchedule(scheduleId, true, true);
    check(!runSessionId.isEmpty(), "schedule started");
    loop.exec();
    check(completed && requests == 5 && approvals == 0, "unattended schedule completed without approval");
    check(seenSystems.size() == 5 && seenSystems[3].contains("version B")
              && seenSystems[4].contains("version B"), "new turn uses updated system prompt");
    QFile unchanged(projectPath + "/sample.txt"); check(unchanged.open(QIODevice::ReadOnly), "unattended file");
    check(unchanged.readAll() == "new", "unattended write rejected");
    int notices = 0; for (const auto &message : core.messages(sessionId)) if (message.role == "notice" && message.meta.value("session_id") == runSessionId) ++notices;
    check(notices == 2, "schedule linked to source session");
    check(core.setProviderKey(providerId, "test-secret", false), "set temporary provider key");
    check(core.keySource(providerId) == "session", "temporary key source");
    QEventLoop probeLoop; bool probeSuccess = false;
    QObject::connect(&core, &wb::Workbench::providerTestFinished, &probeLoop, [&](const QString &id, bool ok, const QString &) {
        probeSuccess = id == providerId && ok; probeLoop.quit();
    });
    check(core.testProvider(providerId), "start provider probe");
    QTimer::singleShot(5000, &probeLoop, &QEventLoop::quit);
    probeLoop.exec();
    check(probeSuccess && requests == 6 && sawProbeAuthorization && sawProbeTools, "provider probe, tools and auth header");
    QEventLoop failureLoop; bool failedClearly = false;
    QObject::connect(&core, &wb::Workbench::providerTestFinished, &failureLoop, [&](const QString &, bool ok, const QString &message) {
        failedClearly = !ok && message.contains("401") && message.contains("invalid test key"); failureLoop.quit();
    });
    check(core.testProvider(providerId), "start failing provider probe");
    QTimer::singleShot(5000, &failureLoop, &QEventLoop::quit);
    failureLoop.exec();
    check(failedClearly, "readable provider authentication error");
    return 0;
}
