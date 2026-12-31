#include <workbench/workbench.hpp>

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
                ++modelCalls;
                lastModelRequest = QJsonDocument::fromJson(bytes->mid(split + 4, length)).object();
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
        check(core.start(sessionId, name + " scenario"), "scenario turn started");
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

    const QString search = run("search", {{"id", "search"}, {"kind", "web_search"}, {"name", "Internet search"},
        {"enabled", true}, {"url", endpoint + "/search?format=rss"}}, "PEARL_SEARCH_FACT", true, 1);
    check(search.contains("https://example.org/pearl") && !search.contains("<rss"), "RSS results parsed with source links");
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
    run("search", {{"id", "search"}, {"kind", "web_search"}, {"name", "Internet search"},
        {"enabled", true}, {"url", endpoint + "/search"}},
        QStringLiteral("当前智能体未获分配此能力"), false, 0);
    check(!hasTool(firstModelRequest, "source_search"),
          "unassigned tool not exposed to model");
    check(core.setProviderEnabled(providerId, false), "disable model connection");
    check(!core.start(sessionId, "should not start") && core.lastError().contains(QStringLiteral("已启用")),
          "disabled model cannot start another turn");
    check(!core.deleteProvider(providerId), "referenced model cannot be deleted");
    check(core.setProviderEnabled(providerId, true), "re-enable model connection");
    return 0;
}
