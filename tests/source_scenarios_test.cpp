#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace {
void check(bool okay, const char *message) {
    if (!okay) { fprintf(stderr, "%s\n", message); exit(1); }
}
QByteArray modelAnswer(const QString &tool, const QJsonObject &args = {}) {
    QJsonObject message{{"role", "assistant"}, {"content", "checking source"}};
    if (!tool.isEmpty()) message.insert("tool_calls", QJsonArray{QJsonObject{
        {"id", "fixture-tool"}, {"type", "function"}, {"function", QJsonObject{
            {"name", tool}, {"arguments", QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))}}}}});
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}},
        {"usage", QJsonObject{{"prompt_tokens", 4}, {"completion_tokens", 2}}}}).toJson(QJsonDocument::Compact);
}
void respond(QTcpSocket *socket, const QByteArray &body, const QByteArray &type) {
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->flush(); socket->disconnectFromHost();
}
QString toolResult(const QJsonObject &request) {
    const QJsonArray messages = request.value("messages").toArray();
    for (int index = messages.size() - 1; index >= 0; --index)
        if (messages.at(index).toObject().value("role") == "tool")
            return messages.at(index).toObject().value("content").toString();
    return {};
}
bool hasTool(const QJsonObject &request, const QString &name) {
    for (const QJsonValue &value : request.value("tools").toArray()) {
        const QJsonObject tool = value.toObject();
        if (tool.value("name").toString() == name || tool.value("function").toObject().value("name").toString() == name)
            return true;
    }
    return false;
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    const QString project = temp.path() + "/project";
    check(temp.isValid() && QDir().mkpath(project + "/skills/example"), "fixture directories");
    QFile skill(project + "/skills/example/SKILL.md");
    check(skill.open(QIODevice::WriteOnly) && skill.write("SKILL_FACT") == 10, "skill fixture");
    skill.close();
    QFile gitFile(project + "/sample.txt");
    check(gitFile.open(QIODevice::WriteOnly) && gitFile.write("sample") == 6, "git file fixture");
    gitFile.close();
    QProcess git;
    git.setWorkingDirectory(project);
    git.start("git", {"init", "-q"});
    const bool gitAvailable = git.waitForStarted(3000) && git.waitForFinished(5000) && git.exitCode() == 0;

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "fixture HTTP server");
    const QString endpoint = "http://127.0.0.1:" + QString::number(server.serverPort());
    QString scenario;
    int modelCalls = 0, sourceCalls = 0;
    QJsonObject lastModelRequest;
    QJsonObject firstModelRequest;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        QTcpSocket *socket = server.nextPendingConnection();
        auto *bytes = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, bytes]() {
            *bytes += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = bytes->indexOf("\r\n\r\n");
            if (split < 0) return;
            const QByteArray header = bytes->left(split);
            int length = 0;
            for (const QByteArray &line : header.split('\n'))
                if (line.toLower().startsWith("content-length:")) length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (bytes->size() < split + 4 + length) return;
            socket->setProperty("answered", true);
            if (header.startsWith("GET /search?")) {
                ++sourceCalls;
                const QUrl queryUrl(QString::fromUtf8(header.split(' ').at(1)));
                check(QUrlQuery(queryUrl).queryItemValue("q") == QStringLiteral("PEARL 虚拟币"), "PEARL search query");
                respond(socket, R"(<?xml version="1.0"?><rss><channel><item><title>PEARL project overview</title><link>https://example.org/pearl</link><description>PEARL_SEARCH_FACT</description></item></channel></rss>)", "text/xml; charset=utf-8");
            } else if (header.startsWith("GET /page")) {
                ++sourceCalls;
                respond(socket, "<html><script>INJECT_TEXT</script><p>PAGE_FACT</p></html>", "text/html; charset=utf-8");
            } else if (header.startsWith("GET /file")) {
                ++sourceCalls;
                respond(socket, "BINARY_PAYLOAD", "application/octet-stream");
            } else {
                lastModelRequest = QJsonDocument::fromJson(bytes->mid(split + 4, length)).object();
                const auto system=lastModelRequest.value("messages").toArray().first().toObject().value("content").toString();
                if (system.contains("工作流的决策节点")) {
                    check(!lastModelRequest.contains("tools"),"routing has no side-effect tools");
                    const auto port=scenario=="search" ? "knowledge" : "fallback";
                    auto reply=QJsonDocument::fromJson(modelAnswer({})).object();
                    const auto decision=QJsonDocument(QJsonObject{{"port",port},{"reason","按用户目标选定资料来源"}});
                    reply.insert("choices",QJsonArray{QJsonObject{{"message",QJsonObject{{"role","assistant"},
                        {"content",QString::fromUtf8(decision.toJson(QJsonDocument::Compact))}}}}});
                    respond(socket,QJsonDocument(reply).toJson(QJsonDocument::Compact),"application/json");
                    return;
                }
                ++modelCalls;
                if (modelCalls == 1) firstModelRequest = lastModelRequest;
                if (modelCalls > 1) { respond(socket, modelAnswer({}), "application/json"); return; }
                QString tool;
                QJsonObject args;
                if (scenario == "search") { tool = "source_search"; args = {{"query", QStringLiteral("PEARL 虚拟币")}}; }
                else if (scenario == "skill") { tool = "source_skill"; args = {{"name", "example"}}; }
                else if (scenario == "git") { tool = "source_repo"; args = {{"query", "status"}}; }
                else if (scenario == "crawl") { tool = "source_crawl"; args = {{"url", endpoint + "/page"}}; }
                else if (scenario == "blocked_crawl") { tool = "source_crawl"; args = {{"url", "https://example.org/page"}}; }
                else if (scenario == "download") { tool = "source_download"; args = {{"url", endpoint + "/file"}, {"path", "downloads/data.bin"}}; }
                else if (scenario == "builtin") { tool = "read_file"; args = {{"path", "sample.txt"}}; }
                else { check(false, "unknown test scenario"); }
                respond(socket, modelAnswer(tool, args), "application/json");
            }
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket,
                         [socket, bytes]() { delete bytes; socket->deleteLater(); });
    });

    wb::Workbench core;
    check(core.open(temp.path() + "/data"), "open workbench");
    const QJsonObject initial = core.capabilityConfig();
    check(initial.value("revision").toInt() == 0
          && initial.value("sources").toArray().first().toObject().value("kind") == "web_search",
          "internet search available on first run");
    const QString projectId = core.addProject(project);
    const QString providerId = core.saveProvider({{}, "Mock", "openai", endpoint + "/v1", "mock", {}});
    check(!projectId.isEmpty() && !providerId.isEmpty(), "project and provider");
    const QString sessionId = core.addSession(projectId, "source scenarios", providerId);
    check(!sessionId.isEmpty(), "session");
    const QString pearlQuestion = QStringLiteral("帮我搜下PEARL 虚拟币的信息");
    QString turnId;
    int revision = 0;
    const auto run = [&](const QString &name, const QJsonObject &source, const QString &expected,
                         bool expectSuccess, int expectedSourceCalls, const QJsonObject &builtinSettings = QJsonObject{}) {
        const QJsonObject saved = core.saveCapabilityConfig({{"sources", QJsonArray{source}},
            {"builtinTools", builtinSettings}}, revision);
        check(saved.value("revision").toInt() == revision + 1, "scenario config saved");
        ++revision;
        scenario = name; modelCalls = 0; sourceCalls = 0; lastModelRequest = {}; firstModelRequest = {};
        QEventLoop loop;
        bool finished = false, success = false;
        const auto connection = QObject::connect(&core, &wb::Workbench::turnFinished, &loop,
            [&](bool okay, const QString &) { finished = true; success = okay; loop.quit(); });
        check(core.start(sessionId, name == "search" ? pearlQuestion : name + " scenario"), "scenario turn started");
        turnId = core.activeTurnId();
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        QObject::disconnect(connection);
        if (!(finished && success && modelCalls == 2 && sourceCalls == expectedSourceCalls))
            fprintf(stderr, "scenario=%s finished=%d success=%d model=%d source=%d expected=%d result=%s\n",
                name.toUtf8().constData(), finished, success, modelCalls, sourceCalls, expectedSourceCalls,
                toolResult(lastModelRequest).toUtf8().constData());
        check(finished && success && modelCalls == 2 && sourceCalls == expectedSourceCalls,
              "scenario completed with one tool call");
        const QString result = toolResult(lastModelRequest);
        if (!result.contains(expected) || (expectSuccess ? result.startsWith("错误：") : !result.startsWith("错误：")))
            fprintf(stderr, "scenario=%s result=%s\n", name.toUtf8().constData(), result.toUtf8().constData());
        check(result.contains(expected) && (expectSuccess ? !result.startsWith("错误：") : result.startsWith("错误：")),
              "expected tool result sent back to model");
        return result;
    };

    const QJsonObject searchSource{{"id", "search"}, {"kind", "web_search"}, {"name", "Internet search"},
                                   {"enabled", true}, {"url", endpoint + "/search?format=rss"}};
    const QString search = run("search", searchSource, "PEARL_SEARCH_FACT", true, 1);
    check(search.contains("https://example.org/pearl") && !search.contains("<rss"), "RSS results parsed with source links");
    bool matchedSearch = false, tracedSearch = false;
    for (const auto &event : core.events(sessionId, 0, 500, turnId)) {
        if (event.type == "workflow.route")
            matchedSearch = event.data.value("routeId") == "knowledge"
                && event.data.value("reason")=="按用户目标选定资料来源";
        if (event.type == "item.started" && event.data.value("sourceKind") == "web_search")
            tracedSearch = event.data.value("sourceName") == "Internet search";
    }
    check(matchedSearch && tracedSearch && hasTool(firstModelRequest, "source_search"),
          "PEARL query selects the knowledge branch and traces the web search source");
    run("skill", {{"id", "skill"}, {"kind", "skills"}, {"name", "Skills"},
        {"enabled", true}, {"path", project + "/skills"}}, "SKILL_FACT", true, 0);
    if (gitAvailable)
        run("git", {{"id", "repo"}, {"kind", "git"}, {"name", "Repository Git"},
            {"enabled", true}}, "sample.txt", true, 0);
    const QJsonObject crawler{{"id", "crawl"}, {"kind", "crawler"}, {"name", "Page crawler"},
                              {"enabled", true}, {"hosts", QJsonArray{"127.0.0.1"}}};
    const QString page = run("crawl", crawler, "PAGE_FACT", true, 1);
    check(!page.contains("INJECT_TEXT"), "crawler strips script contents");
    run("blocked_crawl", crawler, "错误：网页抓取仅允许", false, 0);
    run("download", {{"id", "download"}, {"kind", "download"}, {"name", "Download"},
        {"enabled", true}, {"hosts", QJsonArray{"127.0.0.1"}}}, "downloads/data.bin", true, 1);
    QFile downloaded(project + "/downloads/data.bin");
    check(downloaded.open(QIODevice::ReadOnly) && downloaded.readAll() == "BINARY_PAYLOAD",
          "download committed binary file inside project");
    const QJsonObject disabledSearch{{"id", "search"}, {"kind", "web_search"},
        {"name", "Internet search"}, {"enabled", false}, {"url", endpoint + "/search"}};
    run("search", disabledSearch, QStringLiteral("资料源未配置或已停用"), false, 0);
    check(!hasTool(firstModelRequest, "source_search"),
          "disabled search not exposed to model");
    run("builtin", disabledSearch, QStringLiteral("此内置工具已在能力中心停用"), false, 0,
        {{"read_file", false}});
    check(!hasTool(firstModelRequest, "read_file"),
          "disabled builtin tool not exposed to model");
    QJsonObject workflow = core.globalWorkflow();
    QJsonArray nodes = workflow.value("nodes").toArray();
    for (int index = 0; index < nodes.size(); ++index) {
        QJsonObject agent = nodes.at(index).toObject();
        if (agent.value("type") != "agent") continue;
        agent.insert("capabilityIds", QJsonArray{"read_file"});
        nodes.replace(index, agent);
    }
    workflow.insert("nodes", nodes);
    check(!core.saveGlobalWorkflow(workflow, workflow.value("revision").toInt()).isEmpty(),
          "agent capability assignment saved");
    run("search", searchSource, QStringLiteral("当前智能体未获分配此能力"), false, 0);
    check(!hasTool(firstModelRequest, "source_search"),
          "unassigned tool not exposed to model");

    const auto oldRevision=core.globalWorkflow().value("revision").toInt();
    workflow=wb::directWorkflow();
    workflow.remove("graphVersion");
    nodes = workflow.value("nodes").toArray();
    auto agent = nodes.at(1).toObject();
    agent.insert("capabilityIds", QJsonArray{"read_file", "write_file", "source_search"});
    nodes.replace(1, agent);
    workflow.insert("nodes", nodes);
    QJsonObject route{{"id", "knowledge"}, {"name", "Lookup"}, {"trigger", "chat"}, {"enabled", true},
                      {"keywords", QJsonArray{"PEARL"}},
                      {"capabilityIds", QJsonArray{"read_file", "run_command", "source_search"}}};
    workflow.insert("routes", QJsonArray{route});
    workflow = core.saveGlobalWorkflow(workflow, oldRevision);
    check(!workflow.isEmpty(), "save overlapping branch and agent tool sets");
    run("search", searchSource, "PEARL_SEARCH_FACT", true, 1, {{"read_file", false}});
    const auto preview = core.previewWorkflow(pearlQuestion);
    const auto agents = preview.value("agents").toArray();
    check(!preview.contains("routeId") && preview.value("requiresDecision").toBool() && agents.size() == 2
              && agents.first().toObject().value("capabilityIds") == QJsonArray{"source_search"}
              && firstModelRequest.value("tools").toArray().size() == 1 && hasTool(firstModelRequest, "source_search"),
          "preview and model expose only tools enabled by the source, branch and agent together");
    check(core.saveCapabilityConfig({{"sources", QJsonArray{}}}, revision).isEmpty()
              && core.lastError().contains("source_search") && core.previewWorkflow(pearlQuestion) == preview,
          "a source used by the workflow cannot be deleted and a failed save preserves the preview");
    run("search", disabledSearch, QStringLiteral("资料源未配置或已停用"), false, 0);
    check(!hasTool(firstModelRequest, "source_search") && hasTool(firstModelRequest, "read_file"),
          "a referenced source can be disabled without removing the workflow assignment");
    nodes = workflow.value("nodes").toArray();
    for (int i=0; i<nodes.size(); ++i) {
        auto node=nodes.at(i).toObject();
        if (node.value("type")=="agent" && node.value("id")==agents.first().toObject().value("id")) {
            node.insert("capabilityIds",QJsonArray{"read_file"});
            nodes.replace(i,node);
        }
    }
    workflow.insert("nodes",nodes);
    check(!core.saveGlobalWorkflow(workflow, workflow.value("revision").toInt()).isEmpty(),
          "restrict the branch while the agent retains search permission");
    run("search", searchSource, QStringLiteral("当前智能体未获分配此能力"), false, 0);
    check(hasTool(firstModelRequest, "read_file") && !hasTool(firstModelRequest, "source_search"),
          "branch limits apply to advertised tools and block unexpected model calls before network access");
    check(core.setProviderEnabled(providerId, false), "disable model connection");
    check(!core.start(sessionId, "should not start") && core.lastError().contains(QStringLiteral("已启用")),
          "disabled model cannot start another turn");
    check(!core.deleteProvider(providerId), "referenced model cannot be deleted");
    check(core.setProviderEnabled(providerId, true), "re-enable model connection");
    return 0;
}
