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
    bool sawQuestionAnswer = false;
    bool sawDecline = false;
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
            ++requests;
            const QString bodyText = QString::fromUtf8(buffer->mid(split + 4, length));
            if (requests == 2) sawQuestionAnswer = bodyText.contains("question-1") && bodyText.contains("继续");
            if (requests == 4) sawDecline = bodyText.contains("用户拒绝了此操作");
            QByteArray body;
            if (requests == 1)
                body = R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"write-1","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"first.txt\",\"content\":\"one\"}"}},{"id":"command-1","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"echo approved\"}"}},{"id":"write-2","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"second.txt\",\"content\":\"two\"}"}},{"id":"question-1","type":"function","function":{"name":"ask_user","arguments":"{\"question\":\"继续吗？\"}"}}]}}]})";
            else if (requests == 3)
                body = R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"command-3","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"echo declined\"}"}}]}}]})";
            else if (requests == 5)
                body = R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"command-4","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"echo preapproved\"}"}},{"id":"write-4","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"fourth.txt\",\"content\":\"four\"}"}}]}}]})";
            else
                body = R"({"choices":[{"message":{"role":"assistant","content":"完成"}}]})";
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
    const QString sessionId = core.addSession(projectId, "approval test", providerId);
    check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionId.isEmpty(), "session");

    int approvalCount = 0;
    int questionCount = 0;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &core, [&]() {
        const wb::Pending pending = core.pending();
        if (pending.name == "ask_user") {
            ++questionCount;
            check(!core.approveForTurn(), "bulk approval never answers questions");
            check(core.answerQuestion({{"answer", "继续"}}), "answer question");
        } else {
            ++approvalCount;
            if (approvalCount == 1) check(core.approveForTurn(), "approve remaining operations for turn");
            else check(core.approve(false), "decline in next turn");
        }
    });
    QEventLoop loop;
    bool success = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool ok, const QString &) {
        success = ok; loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(sessionId, "执行多项操作", providerId), "first turn");
    check(!core.deleteSession(sessionId) && core.session(sessionId).id == sessionId,
          "active session cannot be deleted");
    check(!core.deleteProject(projectId) && core.project(projectId).id == projectId,
          "active project cannot be deleted");
    check(!core.updateProject(projectId, {}, temp.path() + "/another"),
          "active project path cannot be changed");
    check(core.branchSession(sessionId).isEmpty(), "active session cannot be branched");
    loop.exec();
    check(success && requests == 2 && approvalCount == 1 && questionCount == 1 && sawQuestionAnswer,
          "first turn completed with one approval and a separate question");
    QFile first(projectPath + "/first.txt");
    QFile second(projectPath + "/second.txt");
    check(first.open(QIODevice::ReadOnly) && first.readAll() == "one", "first file written");
    check(second.open(QIODevice::ReadOnly) && second.readAll() == "two", "second file auto approved");
    bool commandCompleted = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("name") == "run_command"
            && message.content.contains("退出码: 0")) commandCompleted = true;
    check(commandCompleted, "command auto approved");
    check(!core.approveForTurn(), "approval expired after first turn");

    success = false;
    check(core.start(sessionId, "下一轮操作", providerId), "second turn");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(success && requests == 4 && approvalCount == 2 && sawDecline,
          "next turn requires approval and passes decline to model");
    bool declinedCommandExecuted = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("tool_call_id") == "command-3"
            && message.content.contains("退出码: 0")) declinedCommandExecuted = true;
    check(!declinedCommandExecuted, "declined next-turn command was not executed");

    success = false;
    check(core.start(sessionId, "预先授权的任务", providerId, true), "pre-authorized turn");
    check(core.autoApproveTurn(), "pre-authorized mode active");
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    check(success && requests == 6 && approvalCount == 2 && !core.autoApproveTurn(),
          "pre-authorized turn starts without approval and resets on finish");
    QFile fourth(projectPath + "/fourth.txt");
    check(fourth.open(QIODevice::ReadOnly) && fourth.readAll() == "four", "in-project write applied");
    bool preapprovedCommandExecuted = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("tool_call_id") == "command-4"
            && message.content.contains("退出码: 0")) preapprovedCommandExecuted = true;
    check(preapprovedCommandExecuted, "current-turn grant executed opaque command without another prompt");
    return 0;
}
