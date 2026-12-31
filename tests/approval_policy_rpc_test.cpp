#include <rpc_client.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QSqlDatabase>
#include <QSqlQuery>

#include <cstdio>
#include <cstdlib>
#include <functional>

namespace {

QHash<QString, QStringList> observedStatus;

void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

bool waitUntil(const std::function<bool()> &ready, int timeoutMs = 12000, unsigned long pollMs = 20) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(pollMs);
    }
    return ready();
}

QJsonObject toolMessage(const QString &command, int requestNumber) {
    const QString arguments = QString::fromUtf8(QJsonDocument(QJsonObject{{"command", command}})
                                                 .toJson(QJsonDocument::Compact));
    return {{"role", "assistant"},
            {"tool_calls", QJsonArray{QJsonObject{{"id", QStringLiteral("command-%1").arg(requestNumber)},
                                                 {"type", "function"},
                                                 {"function", QJsonObject{{"name", "run_command"},
                                                                          {"arguments", arguments}}}}}}};
}

void respond(QTcpSocket *socket, const QJsonObject &message) {
    const QByteArray body = QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}}})
                                .toJson(QJsonDocument::Compact);
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->flush();
    socket->disconnectFromHost();
}

QString commandForPrompt(const QString &prompt) {
#ifdef Q_OS_WIN
    if (prompt == QLatin1String("READ_ONLY_CASE")) return QStringLiteral("dir /a /b");
    if (prompt == QLatin1String("EXTERNAL_CASE")) return QStringLiteral("dir C:\\Windows");
    if (prompt == QLatin1String("OTHER_PROGRAM_CASE")) return QStringLiteral("type C:\\Windows\\win.ini");
    if (prompt == QLatin1String("QUOTED_EXTERNAL_CASE")) return QStringLiteral("dir \"C:\\Windows\"");
    if (prompt == QLatin1String("EXTERNAL_TURN_SCOPE_CASE")
        || prompt == QLatin1String("EXTERNAL_TURN_NEXT_CASE")
        || prompt == QLatin1String("EXTERNAL_SESSION_GRANT_CASE")
        || prompt == QLatin1String("EXTERNAL_SESSION_RESTART_CASE")
        || prompt == QLatin1String("EXTERNAL_SESSION_DISABLED_CASE")) return QStringLiteral("dir ..");
    if (prompt == QLatin1String("EXTERNAL_SESSION_REPEAT_CASE")) return QStringLiteral("dir C:\\Windows");
    if (prompt == QLatin1String("PARENT_CASE")) return QStringLiteral("dir ..");
    if (prompt == QLatin1String("NEWLINE_SAFE_LOOKALIKE_CASE")) return QStringLiteral("dir /a\r\n/b");
    if (prompt == QLatin1String("CHAIN_CASE")) return QStringLiteral("dir & del delete-source.txt");
    if (prompt == QLatin1String("DELETE_CASE")) return QStringLiteral("del delete-source.txt");
    if (prompt == QLatin1String("MOVE_CASE")) return QStringLiteral("move move-source.txt moved.txt");
    if (prompt == QLatin1String("CRITICAL_CASE")) return QStringLiteral("del C:\\Windows\\win.ini");
#else
    if (prompt == QLatin1String("READ_ONLY_CASE")) return QStringLiteral("pwd");
    if (prompt == QLatin1String("EXTERNAL_CASE")) return QStringLiteral("ls /tmp");
    if (prompt == QLatin1String("OTHER_PROGRAM_CASE")) return QStringLiteral("cat /etc/hosts");
    if (prompt == QLatin1String("QUOTED_EXTERNAL_CASE")) return QStringLiteral("ls '/tmp'");
    if (prompt == QLatin1String("EXTERNAL_TURN_SCOPE_CASE")
        || prompt == QLatin1String("EXTERNAL_TURN_NEXT_CASE")
        || prompt == QLatin1String("EXTERNAL_SESSION_GRANT_CASE")
        || prompt == QLatin1String("EXTERNAL_SESSION_RESTART_CASE")
        || prompt == QLatin1String("EXTERNAL_SESSION_DISABLED_CASE")) return QStringLiteral("ls ..");
    if (prompt == QLatin1String("EXTERNAL_SESSION_REPEAT_CASE")) return QStringLiteral("ls /tmp");
    if (prompt == QLatin1String("PARENT_CASE")) return QStringLiteral("ls ..");
    if (prompt == QLatin1String("NEWLINE_SAFE_LOOKALIKE_CASE")) return QStringLiteral("ls -l\n-a");
    if (prompt == QLatin1String("CHAIN_CASE")) return QStringLiteral("pwd; rm delete-source.txt");
    if (prompt == QLatin1String("DELETE_CASE")) return QStringLiteral("rm delete-source.txt");
    if (prompt == QLatin1String("MOVE_CASE")) return QStringLiteral("mv move-source.txt moved.txt");
    if (prompt == QLatin1String("CRITICAL_CASE")) return QStringLiteral("rm /etc/hosts");
#endif
    return QStringLiteral("echo %1").arg(prompt);
}

QString startTurn(RpcClient &client, const QString &sessionId, const QString &prompt,
                  const QString &providerId) {
    const QJsonObject reply = client.call("start", {{"sessionId", sessionId}, {"prompt", prompt},
                                                   {"providerId", providerId}});
    check(reply.value("ok").toBool(), "start turn RPC");
    const QString turnId = reply.value("result").toObject().value("turnId").toString();
    check(!turnId.isEmpty(), "turn id returned");
    return turnId;
}

QString turnStatus(RpcClient &client, const QString &sessionId, const QString &turnId) {
    const QJsonObject reply = client.call("turns", {{"sessionId", sessionId}});
    check(reply.value("ok").toBool(), "turns RPC");
    for (const QJsonValue &value : reply.value("result").toArray()) {
        const QJsonObject record = value.toObject();
        if (record.value("id").toString() == turnId) return record.value("status").toString();
    }
    return {};
}

void waitCompleted(RpcClient &client, const QString &sessionId, const QString &turnId) {
    if (!waitUntil([&]() { return turnStatus(client, sessionId, turnId) == QLatin1String("completed"); })) {
        for (const QJsonValue &value : client.call("turns", {{"sessionId", sessionId}}).value("result").toArray()) {
            const QJsonObject turn = value.toObject();
            if (turn.value("id").toString() == turnId)
                std::fprintf(stderr, "waitCompleted: prompt=%s status=%s reason=%s\n",
                             qPrintable(turn.value("prompt").toString()),
                             qPrintable(turn.value("status").toString()),
                             qPrintable(turn.value("reason").toString()));
        }
        const QJsonObject active = client.call("active", {{"sessionId", sessionId}}).value("result").toObject();
        std::fprintf(stderr, "active=%s\n", QJsonDocument(active).toJson(QJsonDocument::Compact).constData());
        check(false, "turn completed");
    }
}

QJsonObject waitPending(RpcClient &client, const QString &sessionId, const QString &turnId) {
    QJsonObject pending;
    QJsonObject lastState;
    const bool reached = waitUntil([&]() {
        const QJsonObject reply = client.call("active", {{"sessionId", sessionId}});
        const QJsonObject state = reply.value("result").toObject();
        lastState = state;
        if (!reply.value("ok").toBool() || state.value("turnId").toString() != turnId) return false;
        pending = state.value("pending").toObject();
        return pending.value("name").toString() == QLatin1String("run_command");
    }, 30000, 50);
    if (!reached) {
        QString prompt;
        for (const QJsonValue &value : client.call("turns", {{"sessionId", sessionId}})
                                           .value("result").toArray()) {
            const QJsonObject record = value.toObject();
            if (record.value("id").toString() == turnId) prompt = record.value("prompt").toString();
        }
        std::fprintf(stderr, "waitPending timed out: prompt=%s turn=%s status=%s active=%s\n",
                     qPrintable(prompt), qPrintable(turnId), qPrintable(turnStatus(client, sessionId, turnId)),
                     QJsonDocument(lastState).toJson(QJsonDocument::Compact).constData());
        const QJsonArray events = client.call("events", {{"sessionId", sessionId}, {"turnId", turnId},
                                                          {"limit", 500}}).value("result").toArray();
        for (int i = qMax(0, events.size() - 12); i < events.size(); ++i) {
            const QJsonObject event = events.at(i).toObject();
            const QJsonObject data = event.value("data").toObject();
            std::fprintf(stderr, "  event %s name=%s status=%s item=%s\n",
                         qPrintable(event.value("type").toString()), qPrintable(data.value("name").toString()),
                         qPrintable(data.value("status").toString()), qPrintable(data.value("itemId").toString()));
        }
        const QStringList statuses = observedStatus.value(turnId);
        for (int i = qMax(0, statuses.size() - 12); i < statuses.size(); ++i)
            std::fprintf(stderr, "  status %s\n", qPrintable(statuses.at(i)));
        check(false, "command approval pending");
    }
    return pending;
}

void rejectAndComplete(RpcClient &client, const QString &sessionId, const QString &turnId) {
    check(client.call("approve", {{"turnId", turnId}, {"accepted", false}}).value("ok").toBool(),
          "reject proposed command");
    waitCompleted(client, sessionId, turnId);
}

void writeMarker(const QString &path) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write("keep") == 4, "write marker file");
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    check(temporary.isValid(), "temporary directory");
    const QString projectPath = temporary.path() + "/project";
    const QString dataPath = temporary.path() + "/data";
    check(QDir().mkpath(projectPath), "project directory");
    writeMarker(projectPath + "/delete-source.txt");
    writeMarker(projectPath + "/move-source.txt");

    QTcpServer model;
    check(model.listen(QHostAddress::LocalHost), "mock model port");
    int requestNumber = 0;
    QHash<QString, int> scopedToolResults;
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
            const QJsonObject request = QJsonDocument::fromJson(buffer->mid(split + 4, length)).object();
            const QJsonArray messages = request.value("messages").toArray();
            check(!messages.isEmpty(), "model messages available");
            ++requestNumber;
            QString prompt;
            for (int i = messages.size() - 1; i >= 0; --i) {
                const QJsonObject message = messages.at(i).toObject();
                if (message.value("role") == QLatin1String("user")) {
                    prompt = message.value("content").toString();
                    break;
                }
            }
            check(!prompt.isEmpty(), "current user prompt available");
            if (messages.last().toObject().value("role") == QLatin1String("tool")) {
                if (prompt == QLatin1String("EXTERNAL_TURN_SCOPE_CASE")) {
                    const int completedTools = ++scopedToolResults[prompt];
                    if (completedTools == 1) {
                        respond(socket, toolMessage(commandForPrompt(prompt), requestNumber));
                        return;
                    }
                    if (completedTools == 2) {
                        respond(socket, toolMessage(commandForPrompt(QStringLiteral("OTHER_PROGRAM_CASE")),
                                                    requestNumber));
                        return;
                    }
                }
                respond(socket, {{"role", "assistant"}, {"content", "Done"}});
                return;
            }
            respond(socket, toolMessage(commandForPrompt(prompt), requestNumber));
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() {
            delete buffer;
            socket->deleteLater();
        });
    });

    QString projectId, providerId, sessionA, sessionB;
    {
        RpcClient client;
        check(client.startOwned(dataPath), "start backend");
        projectId = client.call("addProject", {{"path", projectPath}}).value("result").toString();
        const auto direct = client.call("getDefaultWorkflow", {{"preset","direct"}}).value("result").toObject();
        check(client.call("saveGlobalWorkflow", {{"definition", direct}, {"expectedRevision",0}}).value("ok").toBool(),
              "use direct workflow for scripted tool fixture");
        providerId = client.call("saveProvider", {{"provider", QJsonObject{
            {"name", "Approval policy mock"}, {"kind", "openai"},
            {"url", "http://127.0.0.1:" + QString::number(model.serverPort()) + "/v1"},
            {"model", "mock"}}}}).value("result").toString();
        sessionA = client.call("addSession", {{"projectId", projectId}, {"title", "A"},
                                               {"providerId", providerId}}).value("result").toString();
        sessionB = client.call("addSession", {{"projectId", projectId}, {"title", "B"},
                                               {"providerId", providerId}}).value("result").toString();
        check(!projectId.isEmpty() && !providerId.isEmpty() && !sessionA.isEmpty() && !sessionB.isEmpty(),
              "project, model, and sessions created");

        QHash<QString, int> approvalEvents;
        QObject::connect(&client, &RpcClient::eventReceived, &app,
                         [&](const QString &name, const QJsonObject &data) {
            if (name == QLatin1String("approval")) ++approvalEvents[data.value("turnId").toString()];
            if (name == QLatin1String("status"))
                observedStatus[data.value("turnId").toString()].append(data.value("text").toString());
        });

#ifdef Q_OS_WIN
        const QString readTurn = startTurn(client, sessionA, QStringLiteral("READ_ONLY_CASE"), providerId);
        waitCompleted(client, sessionA, readTurn);
        check(approvalEvents.value(readTurn) == 0, "path-free cmd dir does not request approval");
#endif

        const QString turnGrant = startTurn(client, sessionA, QStringLiteral("TURN_GRANT_CASE"), providerId);
        waitPending(client, sessionA, turnGrant);
        check(client.call("approveTurn", {{"turnId", turnGrant}}).value("ok").toBool(),
              "approve current turn");
        waitCompleted(client, sessionA, turnGrant);
        const QString nextTurn = startTurn(client, sessionA, QStringLiteral("NEXT_TURN_CASE"), providerId);
        waitPending(client, sessionA, nextTurn);
        rejectAndComplete(client, sessionA, nextTurn);

        const QString sessionGrant = startTurn(client, sessionA, QStringLiteral("SESSION_GRANT_CASE"), providerId);
        waitPending(client, sessionA, sessionGrant);
        check(client.call("approveSession", {{"turnId", sessionGrant}}).value("ok").toBool(),
              "approve session from a pending command");
        waitCompleted(client, sessionA, sessionGrant);
        check(client.call("sessionAutoApprove", {{"sessionId", sessionA}}).value("result").toBool(),
              "session approval mode enabled");

        const QString sameSession = startTurn(client, sessionA, QStringLiteral("SAME_SESSION_CASE"), providerId);
        waitCompleted(client, sessionA, sameSession);
        check(approvalEvents.value(sameSession) == 0, "same-session opaque command runs under session grant");

        const QString otherSession = startTurn(client, sessionB, QStringLiteral("OTHER_SESSION_CASE"), providerId);
        waitPending(client, sessionB, otherSession);
        rejectAndComplete(client, sessionB, otherSession);

        for (const QString &prompt : {QStringLiteral("EXTERNAL_CASE"), QStringLiteral("QUOTED_EXTERNAL_CASE"),
                                      QStringLiteral("PARENT_CASE"),
                                      QStringLiteral("CHAIN_CASE"), QStringLiteral("NEWLINE_SAFE_LOOKALIKE_CASE"),
                                      QStringLiteral("DELETE_CASE"),
                                      QStringLiteral("MOVE_CASE")}) {
            const QString dangerousTurn = startTurn(client, sessionA, prompt, providerId);
            const QJsonObject pending = waitPending(client, sessionA, dangerousTurn);
            check(pending.value("requiresExplicitApproval").toBool(),
                  "external, delete, and move commands need exact approval despite session grant");
            check(!pending.value("riskReason").toString().isEmpty(), "risk reason shown");
            check(!pending.value("approvalCategory").toString().isEmpty()
                      && !pending.value("approvalScopeHint").toString().isEmpty(),
                  "approval card receives category and scope");
            rejectAndComplete(client, sessionA, dangerousTurn);
        }
        check(QFile::exists(projectPath + "/delete-source.txt")
                  && QFile::exists(projectPath + "/move-source.txt")
                  && !QFile::exists(projectPath + "/moved.txt"),
              "declined destructive commands did not change project files");

        const QString scopedTurn = startTurn(client, sessionA, QStringLiteral("EXTERNAL_TURN_SCOPE_CASE"), providerId);
        const QJsonObject firstExternal = waitPending(client, sessionA, scopedTurn);
        check(firstExternal.value("requiresExplicitApproval").toBool()
                  && firstExternal.value("command").toString()
                         == commandForPrompt(QStringLiteral("EXTERNAL_TURN_SCOPE_CASE")),
              "first external command requires exact approval");
        check(client.call("approveTurn", {{"turnId", scopedTurn}}).value("ok").toBool(),
              "grant exact external command for current turn");
        const QJsonObject differentExternal = waitPending(client, sessionA, scopedTurn);
        check(differentExternal.value("command").toString()
                  == commandForPrompt(QStringLiteral("OTHER_PROGRAM_CASE")),
              "same program with different arguments runs automatically; another program prompts");
        check(approvalEvents.value(scopedTurn) == 2,
              "turn grant did not emit another approval for the exact repeated command");
        rejectAndComplete(client, sessionA, scopedTurn);
        const QString expiredExact = startTurn(client, sessionA, QStringLiteral("EXTERNAL_TURN_NEXT_CASE"), providerId);
        waitPending(client, sessionA, expiredExact);
        rejectAndComplete(client, sessionA, expiredExact);

        const QString exactSession = startTurn(client, sessionA, QStringLiteral("EXTERNAL_SESSION_GRANT_CASE"), providerId);
        const QJsonObject exactProposal = waitPending(client, sessionA, exactSession);
        check(exactProposal.value("requiresExplicitApproval").toBool(), "external grant proposal is explicit");
        check(client.call("approveSession", {{"turnId", exactSession}}).value("ok").toBool(),
              "grant exact external command for this session");
        waitCompleted(client, sessionA, exactSession);
        {
            QSqlDatabase inspect = QSqlDatabase::addDatabase("QSQLITE", "grant-inspect");
            inspect.setDatabaseName(dataPath + "/workbench.sqlite");
            check(inspect.open(), "inspect grant database");
            QSqlQuery grants(inspect);
            grants.prepare("SELECT tool_name,shell,command,project_root FROM session_command_grants WHERE session_id=?");
            grants.addBindValue(sessionA);
            check(grants.exec(), "inspect grant rows");
            bool storedProgramGrant = false;
            while (grants.next())
                if (grants.value(0).toString() == "program"
                    && grants.value(1).toString().isEmpty()
                    && grants.value(3).toString().isEmpty()
                    && grants.value(2).toString().startsWith("program:")) storedProgramGrant = true;
            check(storedProgramGrant, "session program grant is stored with non-null empty scope fields");
        }
        const QString exactRepeat = startTurn(client, sessionA, QStringLiteral("EXTERNAL_SESSION_REPEAT_CASE"), providerId);
        waitCompleted(client, sessionA, exactRepeat);
        check(approvalEvents.value(exactRepeat) == 0,
              "session exact grant permits same external command in next turn");
        const QString differentPath = startTurn(client, sessionA, QStringLiteral("OTHER_PROGRAM_CASE"), providerId);
        waitPending(client, sessionA, differentPath);
        rejectAndComplete(client, sessionA, differentPath);
        const QString differentDelete = startTurn(client, sessionA, QStringLiteral("DELETE_CASE"), providerId);
        waitPending(client, sessionA, differentDelete);
        rejectAndComplete(client, sessionA, differentDelete);
        check(QFile::exists(projectPath + "/delete-source.txt")
                  && QFile::exists(projectPath + "/move-source.txt"),
              "exact external grant did not execute declined destructive operations");
        check(client.call("setSessionFullAutoApprove", {{"sessionId", sessionA}, {"enabled", true}})
                  .value("ok").toBool(), "enable full session approval");
        check(client.call("sessionFullAutoApprove", {{"sessionId", sessionA}})
                  .value("result").toBool(), "full session approval persisted");
        const QString fullTurn = startTurn(client, sessionA, QStringLiteral("OTHER_PROGRAM_CASE"), providerId);
        waitCompleted(client, sessionA, fullTurn);
        check(approvalEvents.value(fullTurn) == 0, "full session approval skips ordinary external read gate");
        const QString criticalTurn = startTurn(client, sessionA, QStringLiteral("CRITICAL_CASE"), providerId);
        for (int step = 1; step <= 3; ++step) {
            const QJsonObject critical = waitPending(client, sessionA, criticalTurn);
            check(critical.value("approvalCategory") == QLatin1String("critical_destructive")
                      && critical.value("confirmationStep").toInt() == step
                      && critical.value("confirmationTotal").toInt() == 3,
                  "critical system command requires every confirmation even in full mode");
            check(!client.call("approveSessionAll", {{"turnId", criticalTurn}}).value("ok").toBool(),
                  "scope approval cannot bypass critical confirmation");
            if (step < 3) check(client.call("approve", {{"turnId", criticalTurn}, {"accepted", true}})
                                    .value("ok").toBool(), "advance one critical confirmation");
            else rejectAndComplete(client, sessionA, criticalTurn);
        }
        check(client.call("setSessionAutoApprove", {{"sessionId", sessionA}, {"enabled", true}})
                  .value("ok").toBool(), "downgrade full approval to program grant");
        check(!client.call("sessionFullAutoApprove", {{"sessionId", sessionA}})
                  .value("result").toBool(), "full session approval downgraded");
    }

    {
        RpcClient client;
        check(client.startOwned(dataPath), "restart backend");
        check(client.call("sessionAutoApprove", {{"sessionId", sessionA}}).value("result").toBool(),
              "session grant survives backend restart");
        check(!client.call("sessionAutoApprove", {{"sessionId", sessionB}}).value("result").toBool(),
              "other session remains ungranted");
        const QString branch = client.call("branchSession", {{"sessionId", sessionA}, {"title", "branch"}})
                                   .value("result").toString();
        check(!branch.isEmpty(), "branch session created");
        check(!client.call("sessionAutoApprove", {{"sessionId", branch}}).value("result").toBool(),
              "new branch does not inherit approval mode");
        const QString persisted = startTurn(client, sessionA, QStringLiteral("PERSISTED_SESSION_CASE"), providerId);
        waitCompleted(client, sessionA, persisted);
        const QString exactPersisted = startTurn(client, sessionA, QStringLiteral("EXTERNAL_SESSION_RESTART_CASE"), providerId);
        waitCompleted(client, sessionA, exactPersisted);
        check(client.call("setSessionAutoApprove", {{"sessionId", sessionA}, {"enabled", false}})
                  .value("ok").toBool(), "disable session approval mode");
        const QString disabled = startTurn(client, sessionA, QStringLiteral("DISABLED_SESSION_CASE"), providerId);
        waitPending(client, sessionA, disabled);
        rejectAndComplete(client, sessionA, disabled);
        const QString exactDisabled = startTurn(client, sessionA, QStringLiteral("EXTERNAL_SESSION_DISABLED_CASE"), providerId);
        waitPending(client, sessionA, exactDisabled);
        rejectAndComplete(client, sessionA, exactDisabled);
    }
    return 0;
}
