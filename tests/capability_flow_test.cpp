#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>

namespace {
void check(bool condition, const char *message) {
    if (!condition) { fprintf(stderr, "%s\n", message); exit(1); }
}
QByteArray answer(const QString &text, const QString &id = {}, const QString &tool = {},
                  const QJsonObject &arguments = {}) {
    QJsonObject message{{"role", "assistant"}, {"content", text}};
    if (!id.isEmpty())
        message.insert("tool_calls", QJsonArray{QJsonObject{{"id", id}, {"type", "function"},
            {"function", QJsonObject{{"name", tool},
                {"arguments", QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}}}}});
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}},
                                     {"usage", QJsonObject{{"prompt_tokens", 8}, {"completion_tokens", 2}}}})
        .toJson(QJsonDocument::Compact);
}
void respond(QTcpSocket *socket, const QByteArray &body) {
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->flush(); socket->disconnectFromHost();
}
}

int main(int argc, char **argv) {
    if (argc > 1 && QByteArray(argv[1]) == "--mcp-fixture") {
        char line[65536];
        while (std::fgets(line, sizeof(line), stdin)) {
            const QJsonObject input = QJsonDocument::fromJson(line).object();
            const int id = input.value("id").toInt();
            if (id != 1 && id != 2) continue;
            const QJsonObject output{{"jsonrpc", "2.0"}, {"id", id},
                {"result", id == 1 ? QJsonObject{{"protocolVersion", "2025-11-25"},
                                                  {"capabilities", QJsonObject{}}}
                                    : QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "text"},
                                                                  {"text", "mcp fact"}}}}}}};
            const QByteArray bytes = QJsonDocument(output).toJson(QJsonDocument::Compact) + '\n';
            std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
            std::fflush(stdout);
            if (id == 2) return 0;
        }
        return 1;
    }
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid() && QDir().mkpath(temp.path() + "/project"), "fixture directories");
    const QString databasePath = temp.path() + "/facts.sqlite";
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "fixture");
        db.setDatabaseName(databasePath);
        check(db.open(), "fixture database open");
        QSqlQuery query(db);
        check(query.exec("CREATE TABLE facts(name TEXT, value TEXT)"), "fixture schema");
        check(query.exec("INSERT INTO facts VALUES('origin','local database')"), "fixture record");
        db.close();
    }
    QSqlDatabase::removeDatabase("fixture");

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock HTTP service");
    int modelRequests = 0, sourceRequests = 0;
    QVector<QJsonObject> modelBodies;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        QTcpSocket *socket = server.nextPendingConnection();
        auto *buffer = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer]() {
            *buffer += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = buffer->indexOf("\r\n\r\n");
            if (split < 0) return;
            const QByteArray header = buffer->left(split);
            int length = 0;
            for (const QByteArray &line : header.split('\n'))
                if (line.toLower().startsWith("content-length:")) length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < split + 4 + length) return;
            socket->setProperty("answered", true);
            if (header.startsWith("GET /knowledge?")) {
                ++sourceRequests;
                check(header.contains("q=architecture"), "knowledge query parameter");
                respond(socket, R"({"source":"fixture","answer":"network fact"})");
            } else if (header.startsWith("POST /vector")) {
                ++sourceRequests;
                const QJsonObject submitted = QJsonDocument::fromJson(buffer->mid(split + 4, length)).object();
                check(submitted.value("query") == "design", "vector POST JSON query");
                respond(socket, R"({"matches":[{"text":"vector fact"}]})");
            } else if (header.startsWith("GET /api?")) {
                ++sourceRequests;
                check(header.contains("q=weather"), "third-party API query parameter");
                respond(socket, R"({"answer":"api fact"})");
            } else {
                ++modelRequests;
                modelBodies.append(QJsonDocument::fromJson(buffer->mid(split + 4, length)).object());
                if (modelRequests == 1)
                    respond(socket, answer("checking facts", "db-1", "source_facts", {{"query", "SELECT name,value FROM facts"}}));
                else if (modelRequests == 2)
                    respond(socket, answer("checking knowledge", "kb-1", "source_knowledge", {{"query", "architecture"}}));
                else if (modelRequests == 4)
                    respond(socket, answer("checking MCP", "mcp-1", "source_mcp", {{"arguments", "{\"target\":\"demo\"}"}}));
                else if (modelRequests == 6)
                    respond(socket, answer("checking vector", "vector-1", "source_vector", {{"query", "design"}}));
                else if (modelRequests == 8)
                    respond(socket, answer("checking API", "api-1", "source_api", {{"query", "weather"}}));
                else if (modelRequests == 10 || modelRequests == 12)
                    respond(socket, answer("external API", "api-confirm", "source_api", {{"query", "weather"}}));
                else respond(socket, answer("final with sources"));
            }
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket,
                         [socket, buffer]() { delete buffer; socket->deleteLater(); });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "open workbench");
    const QString projectId = core.addProject(temp.path() + "/project");
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    const QString endpoint = "http://127.0.0.1:" + QString::number(server.serverPort());
    const QString providerId = core.saveProvider({{}, "Mock", "openai", endpoint + "/v1", "mock-model", {}});
    check(!projectId.isEmpty() && !providerId.isEmpty(), "project and provider");
    const QJsonArray sources{
        QJsonObject{{"id", "facts"}, {"kind", "database_sqlite"}, {"name", "Local facts"},
                    {"enabled", true}, {"path", databasePath}},
        QJsonObject{{"id", "knowledge"}, {"kind", "knowledge_http"}, {"name", "Knowledge endpoint"},
                    {"enabled", true}, {"url", endpoint + "/knowledge"}, {"queryParam", "q"}}
    };
    const QJsonObject saved = core.saveCapabilityConfig({{"sources", sources}}, 0);
    check(saved.value("revision").toInt() == 1, "save capability config");
    check(core.saveCapabilityConfig({{"sources", sources}}, 0).isEmpty(), "reject stale capability revision");
    const QString sessionId = core.addSession(projectId, "capabilities", providerId);
    check(!sessionId.isEmpty(), "session created");
    QEventLoop loop;
    bool finished = false, success = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop, [&](bool ok, const QString &) {
        finished = true; success = ok; loop.quit();
    });
    check(core.start(sessionId, "Use configured facts"), "turn started");
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && success, "turn completed");
    check(modelRequests == 3 && sourceRequests == 1, "model and source request counts");
    const QJsonArray available = modelBodies[0].value("tools").toArray();
    bool factTool = false, knowledgeTool = false;
    for (const QJsonValue &value : available) {
        const QString name = value.toObject().value("function").toObject().value("name").toString();
        factTool |= name == "source_facts";
        knowledgeTool |= name == "source_knowledge";
    }
    check(factTool && knowledgeTool, "model received configured tool schemas");
    const QByteArray second = QJsonDocument(modelBodies[1]).toJson(QJsonDocument::Compact);
    const QByteArray third = QJsonDocument(modelBodies[2]).toJson(QJsonDocument::Compact);
    check(second.contains("local database") && third.contains("network fact"), "source results returned to model");
    bool capabilitySnapshot = false, directOrToolRoute = false, finishNode = false;
    for (const wb::StoredEvent &event : core.events(sessionId)) {
        if (event.type == "capability.snapshot")
            capabilitySnapshot = event.data.value("config").toObject().value("revision").toInt() == 1;
        if (event.type == "execution_flow.node" && event.data.value("nodeId") == "route")
            directOrToolRoute = event.data.value("branch") == "tool";
        if (event.type == "execution_flow.node" && event.data.value("nodeId") == "finish") finishNode = true;
    }
    check(capabilitySnapshot && directOrToolRoute && finishNode, "execution trace records configured route");
    const QJsonObject mcp = core.saveCapabilityConfig({{"sources", QJsonArray{QJsonObject{
        {"id", "mcp"}, {"kind", "mcp_stdio"}, {"name", "Local MCP fixture"}, {"enabled", true},
        {"path", QCoreApplication::applicationFilePath()}, {"toolName", "lookup"},
        {"arguments", QJsonArray{"--mcp-fixture"}}, {"readOnly", true}}}}}, 1);
    check(mcp.value("revision").toInt() == 2, "save MCP capability");
    finished = false; success = false;
    check(core.start(sessionId, "Read configured MCP source"), "MCP turn started");
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && success && modelRequests == 5, "MCP turn completed");
    const QByteArray mcpHistory = QJsonDocument(modelBodies[4]).toJson(QJsonDocument::Compact);
    check(mcpHistory.contains("mcp fact"),
          "MCP stdio result returned to model");
    const QJsonObject vectorConfig = core.saveCapabilityConfig({{"sources", QJsonArray{QJsonObject{
        {"id", "vector"}, {"kind", "vector_http"}, {"name", "Vector fixture"}, {"enabled", true},
        {"url", endpoint + "/vector"}, {"method", "POST"}, {"queryParam", "query"}}}}}, 2);
    check(vectorConfig.value("revision").toInt() == 3, "save vector POST capability");
    finished = false; success = false;
    check(core.start(sessionId, "Read vector source"), "vector turn started");
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && success && modelRequests == 7 && sourceRequests == 2,
          "vector POST turn completed");
    check(QJsonDocument(modelBodies[6]).toJson(QJsonDocument::Compact).contains("vector fact"),
          "vector POST result returned to model");
    const QJsonObject apiConfig = core.saveCapabilityConfig({{"sources", QJsonArray{QJsonObject{
        {"id", "api"}, {"kind", "api_http"}, {"name", "Read-only API"}, {"enabled", true},
        {"url", endpoint + "/api"}, {"queryParam", "q"}, {"readOnly", true}}}}}, 3);
    check(apiConfig.value("revision").toInt() == 4, "save third-party API capability");
    finished = false; success = false;
    check(core.start(sessionId, "Read API source"), "API turn started");
    QTimer::singleShot(12000, &loop, &QEventLoop::quit);
    loop.exec();
    check(finished && success && modelRequests == 9 && sourceRequests == 3,
          "third-party API turn completed");
    check(QJsonDocument(modelBodies[8]).toJson(QJsonDocument::Compact).contains("api fact"),
          "third-party API result returned to model");
    const QJsonObject sanitized = core.saveCapabilityConfig({{"sources", QJsonArray{QJsonObject{
        {"id", "safe"}, {"kind", "git"}, {"name", "Git"}, {"enabled", true}, {"apiKey", "MUST_NOT_PERSIST"}}}}}, 4);
    check(sanitized.value("revision").toInt() == 5, "save sanitized config");
    check(!QJsonDocument(core.capabilityConfig()).toJson().contains("MUST_NOT_PERSIST"), "secret value rejected from storage");
    const auto guarded = core.saveCapabilityConfig({{"sources", QJsonArray{QJsonObject{
        {"id", "api"}, {"kind", "api_http"}, {"name", "External API"}, {"enabled", true},
        {"url", endpoint + "/api"}, {"queryParam", "q"}, {"readOnly", false}}}}}, 5);
    check(guarded.value("revision").toInt() == 6, "save API that requires manual confirmation");
    int confirmations = 0;
    QObject::connect(&core, &wb::Workbench::approvalRequired, &loop, [&] {
        const auto pending = core.pending();
        check(pending.name == "external_source" && pending.requiresExplicitApproval
              && pending.target.contains(endpoint + "/api")
              && QJsonDocument::fromJson(pending.command.toUtf8()).object().value("q") == "weather",
              "external approval shows the exact target and request arguments");
        check(sourceRequests == 3 && !core.approveForTurn() && !core.approveForSession()
              && !core.approveForSessionAll(), "bulk grants cannot accept the pending external call");
        ++confirmations;
        check(core.approve(confirmations == 2), "decline the first call and allow the second once");
    }, Qt::QueuedConnection);
    for (int n=1; n<=2; ++n) {
        finished = success = false;
        check(core.start(sessionId, "Review this API request", providerId, true), "guarded API turn started");
        QTimer::singleShot(12000, &loop, &QEventLoop::quit);
        loop.exec();
        check(finished && success && confirmations == n && sourceRequests == (n == 1 ? 3 : 4),
              "the service receives only the explicitly approved call");
    }
    return 0;
}
