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

bool waitUntil(const std::function<bool()> &ready, int timeoutMs = 12000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(5);
    }
    return ready();
}

void respond(QTcpSocket *socket, const QJsonObject &message) {
    const QByteArray body = QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}}})
                                .toJson(QJsonDocument::Compact);
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->flush();
    socket->disconnectFromHost();
}

QJsonObject toolReply(const QString &name, const QString &id, const QJsonObject &arguments) {
    const QString encoded = QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    return {{"role", "assistant"}, {"tool_calls", QJsonArray{QJsonObject{
        {"id", id}, {"type", "function"}, {"function", QJsonObject{{"name", name}, {"arguments", encoded}}}
    }}}};
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    check(temporary.isValid(), "temporary directory");
    const QString projectPath = temporary.path() + "/project";
    check(QDir().mkpath(projectPath), "project directory");

#ifdef Q_OS_WIN
    const QString command = QStringLiteral(R"(echo WB_PROGRESS:{"percent":15,"stage":"prepare"} & ping 127.0.0.1 -n 6 >NUL & echo WB_PROGRESS:{"percent":90,"stage":"verify"})");
#else
    const QString command = QStringLiteral(R"(printf 'WB_PROGRESS:{"percent":15,"stage":"prepare"}\n'; sleep 5; printf 'WB_PROGRESS:{"percent":90,"stage":"verify"}\n')");
#endif

    QTcpServer model;
    check(model.listen(QHostAddress::LocalHost), "mock provider");
    int jobRequests = 0;
    int duringRequests = 0;
    int afterRequests = 0;
    QObject::connect(&model, &QTcpServer::newConnection, &model, [&]() {
        auto *socket = model.nextPendingConnection();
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
            const QByteArray body = buffer->mid(split + 4, length);
            if (body.contains("write after job")) {
                ++afterRequests;
                respond(socket, afterRequests == 1
                    ? toolReply("write_file", "after-write", {{"path", "after.txt"}, {"content", "done"}})
                    : QJsonObject{{"role", "assistant"}, {"content", "File written after job."}});
            } else if (body.contains("write during job")) {
                ++duringRequests;
                respond(socket, duringRequests == 1
                    ? toolReply("write_file", "during-write", {{"path", "during.txt"}, {"content", "unsafe"}})
                    : QJsonObject{{"role", "assistant"}, {"content", "Conflict was declined."}});
            } else {
                check(body.contains("launch background job"), "job prompt sent to provider");
                ++jobRequests;
                respond(socket, jobRequests == 1
                    ? toolReply("start_background_job", "job-call", {{"title", "长时间备份"},
                        {"command", command}, {"timeout_ms", 120000}})
                    : QJsonObject{{"role", "assistant"}, {"content", "Backup started; check its progress."}});
            }
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() {
            delete buffer;
            socket->deleteLater();
        });
    });

    RpcClient client;
    check(client.startOwned(temporary.path() + "/data"), "headless backend starts");
    const QString projectId = client.call("addProject", {{"path", projectPath}}).value("result").toString();
    const auto direct = client.call("getDefaultWorkflow", {{"preset","direct"}}).value("result").toObject();
    check(client.call("saveGlobalWorkflow", {{"definition", direct}, {"expectedRevision",0}}).value("ok").toBool(),
          "use direct workflow for scripted tool fixture");
    const QString providerId = client.call("saveProvider", {{"provider", QJsonObject{
        {"name", "Background RPC mock"}, {"kind", "openai"},
        {"url", "http://127.0.0.1:" + QString::number(model.serverPort()) + "/v1"}, {"model", "mock"}
    }}}).value("result").toString();
    const QString jobSession = client.call("addSession", {{"projectId", projectId},
        {"title", "job"}, {"providerId", providerId}}).value("result").toString();
    const QString fileSession = client.call("addSession", {{"projectId", projectId},
        {"title", "file"}, {"providerId", providerId}}).value("result").toString();
    check(!projectId.isEmpty() && !providerId.isEmpty() && !jobSession.isEmpty() && !fileSession.isEmpty(),
          "project and sessions created");

    QJsonObject approvalJob;
    QJsonObject approvalDuring;
    QJsonObject approvalAfter;
    bool jobTurnFinished = false;
    bool duringTurnFinished = false;
    bool afterTurnFinished = false;
    QObject::connect(&client, &RpcClient::eventReceived, &app, [&](const QString &name, const QJsonObject &event) {
        if (name == "approval" && event.value("name") == "start_background_job") approvalJob = event;
        if (name == "approval" && event.value("name") == "file_conflict") approvalDuring = event;
        if (name == "approval" && event.value("name") == "write_file") approvalAfter = event;
        if (name == "turnCompleted" && event.value("sessionId") == jobSession) jobTurnFinished = true;
        if (name == "turnCompleted" && event.value("sessionId") == fileSession) {
            if (!duringTurnFinished) duringTurnFinished = true;
            else afterTurnFinished = true;
        }
    });

    const QString jobTurn = client.call("start", {{"sessionId", jobSession},
        {"prompt", "launch background job"}, {"providerId", providerId}})
                                .value("result").toObject().value("turnId").toString();
    check(!jobTurn.isEmpty() && waitUntil([&]() { return !approvalJob.isEmpty(); }),
          "job tool awaits approval");
    check(approvalJob.value("title") == QStringLiteral("长时间备份")
              && approvalJob.value("command") == command
              && approvalJob.value("timeoutMs").toInt() == 120000
              && approvalJob.value("turnId") == jobTurn,
          "approval identifies exact background command and timeout");
    check(client.call("approve", {{"turnId", jobTurn}, {"accepted", true}}).value("ok").toBool(),
          "approved job launch");
    check(waitUntil([&]() { return jobTurnFinished; }), "conversation turn finishes while job runs");

    QString jobId;
    check(waitUntil([&]() {
        const QJsonArray jobs = client.call("jobs", {{"sessionId", jobSession}}).value("result").toArray();
        if (jobs.isEmpty()) return false;
        jobId = jobs.first().toObject().value("jobId").toString();
        return !jobId.isEmpty() && jobs.first().toObject().value("status") == "running";
    }), "job remains running after conversation turn");
    {
        RpcClient viewer;
        check(viewer.connectTo(client.socketName()), "second frontend attaches to job");
        check(viewer.call("job", {{"jobId", jobId}}).value("result").toObject().value("jobId") == jobId,
              "second frontend reads progress");
    }
    check(client.call("job", {{"jobId", jobId}}).value("result").toObject().value("status") == "running",
          "closing second frontend leaves job running");

    const QString duringTurn = client.call("start", {{"sessionId", fileSession},
        {"prompt", "write during job"}, {"providerId", providerId}})
                                   .value("result").toObject().value("turnId").toString();
    check(!duringTurn.isEmpty() && waitUntil([&]() { return !approvalDuring.isEmpty(); }),
          "another session sees file conflict while background job owns command lease");
    check(approvalDuring.value("conflictingSessionId") == jobSession
              && approvalDuring.value("conflictingTurnId") == jobTurn,
          "conflict names the background job owner");
    check(client.call("approve", {{"turnId", duringTurn}, {"accepted", false}}).value("ok").toBool(),
          "decline conflicting write");
    check(waitUntil([&]() { return duringTurnFinished; }), "declined turn completes");
    check(!QFile::exists(projectPath + "/during.txt"), "conflicting file was not written");

    check(waitUntil([&]() {
        return client.call("job", {{"jobId", jobId}}).value("result").toObject().value("status") == "completed";
    }, 15000), "background job completes independently");
    const QJsonObject finished = client.call("job", {{"jobId", jobId}}).value("result").toObject();
    check(finished.value("percent").toDouble() == 100.0 && finished.value("logTail").isString(),
          "completed progress can be reopened from persisted job record");

    const QString afterTurn = client.call("start", {{"sessionId", fileSession},
        {"prompt", "write after job"}, {"providerId", providerId}})
                                  .value("result").toObject().value("turnId").toString();
    check(!afterTurn.isEmpty() && waitUntil([&]() { return afterTurnFinished; }),
          "in-project write completes after job releases lease");
    check(approvalAfter.isEmpty(), "ordinary in-project write does not request approval");
    QFile written(projectPath + "/after.txt");
    check(written.open(QIODevice::ReadOnly) && written.readAll() == "done", "post-job file written");
    return 0;
}
