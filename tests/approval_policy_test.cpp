#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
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
QByteArray replyFor(const QJsonObject &message) {
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}}})
        .toJson(QJsonDocument::Compact);
}
QJsonObject toolReply(const QString &id, const QString &name, const QJsonObject &arguments) {
    return {{"role", "assistant"}, {"tool_calls", QJsonArray{QJsonObject{
        {"id", id}, {"type", "function"}, {"function", QJsonObject{
            {"name", name}, {"arguments", QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}}}
    }}}};
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "project directory");
    QTcpServer model;
    check(model.listen(QHostAddress::LocalHost), "local model");
    int safeRequests = 0, writeRequests = 0, opaqueRequests = 0, explicitRequests = 0;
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
            QJsonObject answer;
            if (body.contains("SAFE_CASE")) {
                ++safeRequests;
#ifdef Q_OS_WIN
                answer = safeRequests == 1 ? toolReply("safe", "run_command", {{"command", "dir /a /b"}})
#else
                answer = safeRequests == 1 ? toolReply("safe", "run_command", {{"command", "pwd"}})
#endif
                    : QJsonObject{{"role", "assistant"}, {"content", "safe done"}};
            } else if (body.contains("WRITE_CASE")) {
                ++writeRequests;
                answer = writeRequests == 1 ? toolReply("write", "write_file", {{"path", "safe.txt"}, {"content", "saved"}})
                    : QJsonObject{{"role", "assistant"}, {"content", "write done"}};
            } else if (body.contains("OPAQUE_CASE")) {
                ++opaqueRequests;
                answer = opaqueRequests == 1 ? toolReply("opaque", "run_command", {{"command", "echo OPAQUE_CASE"}})
                    : QJsonObject{{"role", "assistant"}, {"content", "opaque done"}};
            } else {
                check(body.contains("EXPLICIT_CASE"), "recognized prompt");
                ++explicitRequests;
#ifdef Q_OS_WIN
                answer = explicitRequests <= 2 ? toolReply(QStringLiteral("explicit-%1").arg(explicitRequests), "run_command", {{"command", "dir .."}})
#else
                answer = explicitRequests <= 2 ? toolReply(QStringLiteral("explicit-%1").arg(explicitRequests), "run_command", {{"command", "ls .."}})
#endif
                    : QJsonObject{{"role", "assistant"}, {"content", "explicit done"}};
            }
            const QByteArray response = replyFor(answer);
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(response.size()) + "\r\n\r\n" + response);
            socket->flush();
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() {
            delete buffer;
            socket->deleteLater();
        });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "open store");
    const QString project = core.addProject(projectPath);
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const QString provider = core.saveProvider({{}, "approval test", "openai",
        "http://127.0.0.1:" + QString::number(model.serverPort()) + "/v1", "mock", {}});
    check(!project.isEmpty() && !provider.isEmpty(), "project and provider");
    int approvals = 0;
    int completions = 0;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &app, [&]() { ++approvals; });
    QObject::connect(&core, &wb::Workbench::turnFinished, &app, [&](bool success, const QString &) {
        check(success, "turn completed successfully");
        ++completions;
    });

    const QString safeSession = core.addSession(project, "safe", provider);
    check(core.start(safeSession, "SAFE_CASE", provider), "start safe command");
    check(waitUntil([&]() { return completions == 1; }), "safe command completed");
    check(approvals == 0 && safeRequests == 2, "path-free directory listing ran without approval");

    const QString writeSession = core.addSession(project, "write", provider);
    check(core.start(writeSession, "WRITE_CASE", provider), "start in-project write");
    check(waitUntil([&]() { return completions == 2; }), "project write completed");
    QFile written(projectPath + "/safe.txt");
    check(approvals == 0 && written.open(QIODevice::ReadOnly) && written.readAll() == "saved",
          "in-project write ran without approval and persisted");

    const QString opaqueSession = core.addSession(project, "opaque", provider);
    check(core.start(opaqueSession, "OPAQUE_CASE", provider), "start opaque command");
    check(waitUntil([&]() { return approvals == 1; }), "opaque command asks for approval");
    check(core.pending().approvalCategory == "opaque_command" && !core.pending().requiresExplicitApproval,
          "opaque command can use turn or session grant");
    check(core.approve(false), "decline opaque command");
    check(waitUntil([&]() { return completions == 3; }), "declined opaque command completes");

    const QString explicitSession = core.addSession(project, "external", provider);
    check(core.setSessionAutoApprove(explicitSession, true), "enable persistent session mode");
    check(core.start(explicitSession, "EXPLICIT_CASE", provider, true), "start explicit command");
    check(waitUntil([&]() { return approvals == 2; }), "external path asks even under both grants");
    check(core.pending().approvalCategory == "external_access" && core.pending().requiresExplicitApproval,
          "external path categorized and requires exact approval");
    check(!core.pending().riskReason.isEmpty() && !core.pending().approvalScopeHint.isEmpty(),
          "external access describes risk and exact approval scope");
    check(core.approveForTurn(), "grant exact external command for current turn");
    check(waitUntil([&]() { return completions == 4; }, 20000), "repeated exact external command completes");
    check(explicitRequests == 3 && approvals == 2, "second exact command did not request approval");
    return 0;
}
