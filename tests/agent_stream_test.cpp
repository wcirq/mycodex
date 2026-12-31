#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>
#include <workbench/gateway.hpp>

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
#ifdef Q_OS_WIN
constexpr int binaryRequestNumber = 8;
#else
constexpr int binaryRequestNumber = 6;
#endif
void check(bool condition, const char *message) {
    if (!condition) { fprintf(stderr, "%s\n", message); exit(1); }
}

QByteArray event(const QByteArray &json) { return "data: " + json + "\n\n"; }

QByteArray streamedResponse(int requestNumber) {
    QByteArray body;
    if (requestNumber == 1) {
        body += event(R"({"choices":[{"delta":{"content":"开始检索"}}]})");
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"search-1","type":"function","function":{"name":"search_code","arguments":"{\"query\":\"target_value\"}"}}]}}]})");
    } else if (requestNumber == 2) {
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"patch-1","type":"function","function":{"name":"apply_patch","arguments":"{\"path\":\"main.cpp\",\"edits\":[{\"old_text\":\"target_value = 7\",\"new_text\":\"target_value = 8\"}]}"}}]}}]})");
    } else if (requestNumber == 4) {
#ifdef Q_OS_WIN
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"command-1","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"echo 中文测试 & exit /b 7\"}"}}]}}]})");
#else
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"command-1","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"exit 7\"}"}}]}}]})");
#endif
#ifdef Q_OS_WIN
    } else if (requestNumber == 6) {
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"command-2","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"Write-Output 'PowerShell中文'; exit 9\",\"shell\":\"powershell\"}"}}]}}]})");
#endif
    } else if (requestNumber == binaryRequestNumber) {
#ifdef Q_OS_WIN
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"command-binary","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"type payload.bin\"}"}}]}}]})");
#else
        body += event(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"command-binary","type":"function","function":{"name":"run_command","arguments":"{\"command\":\"cat payload.bin\"}"}}]}}]})");
#endif
    } else {
        body += event(R"({"choices":[{"delta":{"content":"修改"}}]})");
        body += event(R"({"choices":[{"delta":{"content":"完成"}}]})");
    }
    body += event(R"({"choices":[],"usage":{"prompt_tokens":10,"completion_tokens":2}})");
    body += "data: [DONE]\n\n";
    return body;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temp directory");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "project directory");
    QFile file(projectPath + "/main.cpp");
    check(file.open(QIODevice::WriteOnly), "fixture open");
    file.write("int target_value = 7;\n");
    file.close();
    QFile payload(projectPath + "/payload.bin");
    check(payload.open(QIODevice::WriteOnly), "binary fixture open");
    check(payload.write(QByteArray::fromHex("1f8b0800000000000003aabbcc")) == 13, "binary fixture write");
    payload.close();

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock provider listen");
    int requests = 0;
    bool requestedStreaming = true;
    bool binaryModelContextClean = false;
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
            requestedStreaming &= buffer->mid(split + 4, length).contains("\"stream\":true");
            const int requestNumber = ++requests;
            if (requestNumber == binaryRequestNumber + 1) {
                const auto submitted = QJsonDocument::fromJson(buffer->mid(split + 4, length)).object();
                for (const auto &entry : submitted.value("messages").toArray()) {
                    const auto item = entry.toObject();
                    const QString content = item.value("content").toString();
                    if (item.value("role").toString() == "tool" && content.contains("检测到二进制命令输出")
                        && !content.contains(QChar(0xfffd)) && !content.contains(QChar(0)))
                        binaryModelContextClean = true;
                }
            }
            const QByteArray body = streamedResponse(requestNumber);
            const QByteArray header = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n";
            const int midpoint = body.size() / 2;
            socket->write(header + body.left(midpoint));
            socket->flush();
            QTimer::singleShot(30, socket, [socket, body, midpoint]() {
                socket->write(body.mid(midpoint));
                socket->flush();
                socket->disconnectFromHost();
            });
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() { delete buffer; socket->deleteLater(); });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "open store");
    const QString projectId = core.addProject(projectPath);
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const QString providerId = core.saveProvider({{}, "Mock SSE", "openai", "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1", "mock", {}});
    const QString sessionId = core.addSession(projectId, "stream test", providerId);
    check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionId.isEmpty(), "create task scope");

    QString deltas;
    QString commandDeltas;
    int approvals = 0;
    bool failedCommandItem = false;
    bool failedPowerShellItem = false;
    bool binaryCommandItem = false;
    QObject::connect(&core, &wb::Workbench::outputDelta, &core, [&](const QString &id, const QString &delta) {
        if (id == sessionId) deltas += delta;
    });
    QObject::connect(&core, &wb::Workbench::toolOutputDelta, &core, [&](const QString &id, const QString &delta) {
        if (id == sessionId) commandDeltas += delta;
    });
    QObject::connect(&core, &wb::Workbench::approvalRequired, &core, [&]() {
        ++approvals;
        const auto pending = core.pending();
        if (pending.name == "run_command") {
            if (pending.command == "type payload.bin" || pending.command == "cat payload.bin") {
                check(core.approve(true), "approve binary command");
                return;
            }
#ifdef Q_OS_WIN
            if (pending.shell == "powershell")
                check(pending.command == "Write-Output 'PowerShell中文'; exit 9", "PowerShell command approval details");
            else
                check(pending.shell == "cmd" && pending.command == "echo 中文测试 & exit /b 7", "cmd approval details");
#else
            check(pending.shell == "sh" && pending.command == "exit 7", "command approval details");
#endif
            check(core.approve(true), "approve command");
            return;
        }
        check(false, "in-project patch must not request approval");
    });
    QObject::connect(&core, &wb::Workbench::itemCompleted, &core,
                     [&](const QString &, const QString &, const QString &itemId, const QString &, const QJsonObject &data) {
        if (itemId == "command-1") failedCommandItem = data.value("status") == "failed" && data.value("exitCode").toInt() == 7;
        if (itemId == "command-2") failedPowerShellItem = data.value("status") == "failed" && data.value("exitCode").toInt() == 9;
        if (itemId == "command-binary") binaryCommandItem = data.value("status") == "completed" && data.value("exitCode").toInt() == 0;
    });

    QEventLoop loop;
    bool success = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool ok, const QString &) { success = ok; loop.quit(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(sessionId, "找到 target_value 并改成 8", providerId), "start turn");
    loop.exec();

    if (!(success && requests == 3 && requestedStreaming))
        fprintf(stderr, "stream state: success=%d requests=%d streaming=%d error=%s deltas=%s\n",
                success, requests, requestedStreaming, qPrintable(core.lastError()), qPrintable(deltas));
    check(success && requests == 3 && requestedStreaming, "streamed tool loop completed");
    check(approvals == 0, "in-project patch auto applied without approval");
    check(deltas.contains("开始检索") && deltas.contains("修改完成"), "assistant text streamed incrementally");
    QFile updated(projectPath + "/main.cpp");
    check(updated.open(QIODevice::ReadOnly), "open patched file");
    const QByteArray changedContent = updated.readAll();
    if (changedContent != "int target_value = 8;\n") {
        fprintf(stderr, "patched bytes: %s\n", changedContent.constData());
        for (const auto &message : core.messages(sessionId))
            fprintf(stderr, "message %s: %s\n", qPrintable(message.role), qPrintable(message.content));
    }
    check(changedContent == "int target_value = 8;\n", "patch applied");
    bool sawSearch = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("name") == "search_code" && message.content.contains("main.cpp")) sawSearch = true;
    check(sawSearch, "search result returned to agent");

    success = false;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(sessionId, "运行一个失败的验证命令", providerId), "start command turn");
    loop.exec();
    check(success && requests == 5 && approvals == 1 && failedCommandItem, "nonzero command has failed item status");
#ifdef Q_OS_WIN
    check(commandDeltas.contains("中文测试"), "Windows command output decoded while streaming");
    bool decodedToolResult = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("name") == "run_command"
            && message.content.contains("中文测试")) decodedToolResult = true;
    check(decodedToolResult, "Windows command output decoded for model");

    success = false;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(sessionId, "运行 PowerShell 验证命令", providerId), "start PowerShell turn");
    loop.exec();
    check(success && requests == 7 && approvals == 2 && failedPowerShellItem,
          "PowerShell command selected and executed");
    check(commandDeltas.contains("PowerShell中文"), "PowerShell output decoded while streaming");
#endif

    commandDeltas.clear();
    success = false;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    check(core.start(sessionId, "运行一个输出压缩字节的命令", providerId), "start binary output turn");
    loop.exec();
    check(success && requests == binaryRequestNumber + 1 && binaryCommandItem && binaryModelContextClean,
          "binary output hidden from model request");
    check(commandDeltas.contains("检测到二进制命令输出") && !commandDeltas.contains(QChar(0xfffd))
          && !commandDeltas.contains(QChar(0)), "binary output hidden from live UI deltas");
    bool cleanStoredResult = false;
    for (const auto &message : core.messages(sessionId))
        if (message.role == "tool" && message.meta.value("tool_call_id").toString() == "command-binary")
            cleanStoredResult = message.content.contains("检测到二进制命令输出")
                && !message.content.contains(QChar(0xfffd)) && !message.content.contains(QChar(0));
    check(cleanStoredResult, "binary output hidden from stored tool result");

    wb::Message oldCommand;
    oldCommand.role = "tool";
    oldCommand.content = QStringLiteral("退出码: 0\n乱码：\ufffd\ufffd");
    oldCommand.meta = {{"name", "run_command"}, {"tool_call_id", "old-command"}};
    wb::Message validCommand = oldCommand;
    validCommand.content = QStringLiteral("退出码: 1\n中文错误：路径不存在");
    validCommand.meta.insert("tool_call_id", "valid-command");
    const auto request = wb::Gateway::build({{}, "Mock", "openai", "http://127.0.0.1:1/v1", "mock", {}},
                                            "test", {oldCommand, validCommand}, "", false, false);
    const auto history = request.body.value("messages").toArray();
    check(history.size() == 3 && history.at(1).toObject().value("content").toString().contains("历史命令输出包含乱码")
          && history.at(2).toObject().value("content").toString() == validCommand.content,
          "old corrupt command hidden in request while valid Chinese stays intact");
    check(oldCommand.content.contains(QChar(0xfffd)), "historical stored content untouched");
    return 0;
}
