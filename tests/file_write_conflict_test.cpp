#include <workbench/file_write_coordinator.hpp>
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

#include <functional>

namespace {
void check(bool condition, const char *message) { if (!condition) qFatal("%s", message); }

bool waitFor(const std::function<bool()> &ready, int timeoutMs = 10000) {
    if (ready()) return true;
    QEventLoop loop;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&]() { if (ready()) loop.quit(); });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    poll.start(); loop.exec();
    return ready();
}

QByteArray toolReply(const QString &id, const QString &name, const QJsonObject &arguments) {
    const QJsonObject function{{"name", name},
                               {"arguments", QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}};
    const QJsonObject call{{"id", id}, {"type", "function"}, {"function", function}};
    const QJsonObject message{{"role", "assistant"}, {"tool_calls", QJsonArray{call}}};
    const QJsonObject choice{{"message", message}};
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{choice}}}).toJson(QJsonDocument::Compact);
}

QString latestUserPrompt(const QJsonObject &request) {
    const QJsonArray messages = request.value("messages").toArray();
    for (int i = messages.size() - 1; i >= 0; --i) {
        const QJsonObject message = messages.at(i).toObject();
        if (message.value("role") == "user") return message.value("content").toString();
    }
    return {};
}

QByteArray providerReply(const QString &prompt, int callNumber) {
    if (callNumber > 1)
        return R"({"choices":[{"message":{"role":"assistant","content":"任务完成"}}]})";
    if (prompt == "task-A")
        return toolReply("write-a", "write_file", {{"path", "shared.txt"}, {"content", "A"}});
    if (prompt == "task-B")
        return toolReply("patch-b", "apply_patch", {{"path", "shared.txt"},
            {"edits", QJsonArray{QJsonObject{{"old_text", "base"}, {"new_text", "B"}}}}});
    if (prompt == "task-C")
        return toolReply("write-c", "write_file", {{"path", "shared.txt"}, {"content", "C"}});
    if (prompt == "task-D")
        return toolReply("patch-d", "apply_patch", {{"path", "shared.txt"},
            {"edits", QJsonArray{QJsonObject{{"old_text", "A"}, {"new_text", "D"}}}}});
    return R"({"choices":[{"message":{"role":"assistant","content":"未知任务"}}]})";
}

QByteArray fileContent(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    check(temporary.isValid(), "temp directory");
    const QString projectPath = temporary.path() + "/project";
    const QString dataPath = temporary.path() + "/data";
    check(QDir().mkpath(projectPath), "project directory");
    const QString target = projectPath + "/shared.txt";
    {
        QFile file(target);
        check(file.open(QIODevice::WriteOnly) && file.write("base") == 4, "seed file");
    }

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock provider");
    QHash<QString, int> calls;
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
            const QJsonObject request = QJsonDocument::fromJson(buffer->mid(split + 4, length)).object();
            const QString prompt = latestUserPrompt(request);
            const QByteArray body = providerReply(prompt, ++calls[prompt]);
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->flush(); socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() {
            delete buffer; socket->deleteLater();
        });
    });

    wb::Workbench setup;
    check(setup.open(dataPath), "open setup store");
    const QString projectId = setup.addProject(projectPath);
    check(!setup.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const QString providerId = setup.saveProvider({{}, "Mock", "openai",
        "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1", "mock", {}});
    const QString sessionA = setup.addSession(projectId, "A", providerId);
    const QString sessionB = setup.addSession(projectId, "B", providerId);
    check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionA.isEmpty() && !sessionB.isEmpty(), "setup records");

    wb::FileWriteCoordinator coordinator;
    wb::Workbench workerB;
    check(workerB.open(dataPath, false), "workbench connection");
    workerB.setFileWriteCoordinator(&coordinator);
    int doneB = 0;
    QObject::connect(&workerB, &wb::Workbench::turnFinished, &app, [&](bool, const QString &) { ++doneB; });

    // Hold a real coordinator lease for another session. In-project writes now
    // execute without a routine approval pause, so this controlled lease keeps
    // the conflict deterministic while exercising the same backend gate.
    const wb::FileWriteCoordinator::Owner firstWriter{sessionA, "other-turn", "other-item"};
    check(coordinator.reserveFile(target, firstWriter), "other session holds file lease");
    check(workerB.start(sessionB, "task-B", providerId, true), "start B concurrently with file writer");
    check(waitFor([&]() { return workerB.pending().name == "file_conflict"; }), "B waits for explicit conflict choice");
    check(workerB.pending().conflictingTurnId == firstWriter.turnId && workerB.autoApproveTurn()
              && fileContent(target) == "base", "turn approval cannot bypass another task's file reservation");
    check(workerB.approve(true), "B user accepts conflict wait");
    check(workerB.pending().name.isEmpty() && fileContent(target) == "base", "B waits without writing");
    {
        QFile file(target);
        check(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write("A") == 1,
              "other session changes file before releasing lease");
    }
    coordinator.releaseFile(target, firstWriter);
    check(waitFor([&]() { return doneB == 1; }), "B turn completes after lease release");
    check(fileContent(target) == "A", "B did not overwrite A after stale patch preview");
    bool sawStalePatch = false;
    for (const auto &message : workerB.messages(sessionB))
        if (message.role == "tool" && message.content.contains("旧内容未找到")) sawStalePatch = true;
    check(sawStalePatch, "B revalidated patch against latest file contents");

    const wb::FileWriteCoordinator::Owner secondWriter{sessionA, "cancelled-turn", "cancelled-item"};
    check(coordinator.reserveFile(target, secondWriter), "other session holds second lease");
    check(workerB.start(sessionB, "task-D", providerId, true), "start D concurrently");
    check(waitFor([&]() { return workerB.pending().name == "file_conflict"; }), "D sees conflict");
    check(workerB.approve(true), "D accepts waiting");
    coordinator.releaseFile(target, secondWriter);
    check(waitFor([&]() { return doneB == 2; }), "lease release resumes D");
    check(fileContent(target) == "D", "D writes after other session releases file");

    wb::FileWriteCoordinator standalone;
    const wb::FileWriteCoordinator::Owner command{"command-session", "command-turn", "command-item"};
    const wb::FileWriteCoordinator::Owner file{"file-session", "file-turn", "file-item"};
    wb::FileWriteCoordinator::Owner conflict;
    check(standalone.reserveCommand(projectPath, command), "reserve project command");
    check(!standalone.reserveFile(target, file, &conflict) && conflict.turnId == command.turnId,
          "project command prevents app-managed file write");
    standalone.releaseCommand(projectPath, command);
    check(standalone.reserveFile(target, file), "file reserve after command");
    check(!standalone.reserveCommand(projectPath, command, &conflict) && conflict.turnId == file.turnId,
          "pending file edit prevents project command");
    standalone.releaseFile(target, file);
    check(standalone.reserveCommand(projectPath, command), "project command resumes after file release");
    standalone.releaseCommand(projectPath, command);
    return 0;
}
