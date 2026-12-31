#include <workbench/gateway.hpp>
#include <workbench/workbench.hpp>
#include <workbench/workspace.hpp>
#include <workbench/credential_store.hpp>
#include <workbench/store.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>

namespace {
void check(bool condition, const char *message) { if (!condition) { fprintf(stderr, "%s\n", message); exit(1); } }

void testProjectSessionManagement() {
    QTemporaryDir temp;
    check(temp.isValid(), "management temp directory");
    const QString firstPath = temp.path() + "/first";
    const QString movedPath = temp.path() + "/moved";
    const QString otherPath = temp.path() + "/other";
    const QString dataPath = temp.path() + "/data";
    check(QDir().mkpath(firstPath) && QDir().mkpath(movedPath) && QDir().mkpath(otherPath), "management project directories");
    QFile file(movedPath + "/keep.txt");
    check(file.open(QIODevice::WriteOnly) && file.write("keep") == 4, "management project file");
    file.close();
    QString projectId, otherProjectId, sourceId, branchId, scheduleId, runId, turnId;
    qint64 cutoffId = 0;
    {
        wb::Workbench core;
        check(core.open(dataPath), "management open database");
        projectId = core.addProject(firstPath, "Original");
        otherProjectId = core.addProject(otherPath, "Other");
        check(!projectId.isEmpty() && !otherProjectId.isEmpty(), "management create projects");
        check(core.renameProject(projectId, "Renamed"), "rename project");
        check(core.updateProject(projectId, {}, movedPath), "move project binding");
        check(core.project(projectId).path == QFileInfo(movedPath).canonicalFilePath(), "canonical project path");
        check(!core.updateProject(otherProjectId, {}, movedPath), "reject duplicate project directory");
        check(!core.renameProject(projectId, "  "), "reject blank project name");
        const QString providerId = core.saveProvider({{}, "Management API", "openai", "http://127.0.0.1:9999/v1", "test-model", {}});
        check(!providerId.isEmpty(), "management provider");
        sourceId = core.addSession(projectId, "Source", providerId);
        check(!sourceId.isEmpty(), "management source session");
        wb::Store history;
        check(history.open(dataPath), "management history store");
        check(history.appendMessage(sourceId, "user", "First question", {}) > 0, "source user message");
        const QJsonArray calls{QJsonObject{{"id", "tool-1"}, {"function", QJsonObject{{"name", "read_file"}, {"arguments", "{}"}}}}};
        const qint64 toolAssistantId = history.appendMessage(sourceId, "assistant", "Checking", {{"tool_calls", calls}});
        check(toolAssistantId > 0, "source assistant tool call");
        const qint64 toolId = history.appendMessage(sourceId, "tool", "file contents", {{"tool_call_id", "tool-1"}});
        cutoffId = history.appendMessage(sourceId, "assistant", "Answer", {});
        check(toolId > 0 && cutoffId > 0, "source tool and answer");
        check(history.appendMessage(sourceId, "notice", "scheduler notice", {}) > 0, "source notice");
        check(history.appendMessage(sourceId, "user", "Second question", {}) > 0, "source later user message");
        turnId = history.beginTurn(sourceId, "First question");
        check(!turnId.isEmpty() && history.appendEvent(turnId, "item.started", {{"itemId", "x"}}) > 0,
              "source turn and event");
        check(history.finishTurn(turnId, "completed", "done"), "finish source turn");
        check(history.addUsage(sourceId, "test-model", 12, 4, true), "source usage");
        wb::Schedule schedule; schedule.projectId = projectId; schedule.sourceSessionId = sourceId;
        schedule.name = "linked"; schedule.prompt = "inspect"; schedule.providerId = providerId; schedule.intervalMinutes = 60;
        scheduleId = core.addSchedule(schedule);
        check(!scheduleId.isEmpty(), "management linked schedule");
        runId = history.beginScheduleRun(scheduleId, true);
        check(!runId.isEmpty() && history.attachRunSession(runId, sourceId), "management linked schedule run");
        history.finishScheduleRun(runId, "completed");
        check(core.branchSession(sourceId, {}, toolId).isEmpty(), "reject branch at tool message");
        check(core.branchSession(sourceId, {}, toolAssistantId).isEmpty()
                  && core.lastError().contains("工具调用"), "reject branch at assistant tool call");
        branchId = core.branchSession(sourceId, "Branch", cutoffId);
        check(!branchId.isEmpty(), "branch at assistant message");
        const auto branch = core.session(branchId);
        check(branch.projectId == projectId && branch.providerId == providerId && branch.title == "Branch",
              "branch keeps project and provider");
        const auto branchedMessages = core.messages(branchId);
        check(branchedMessages.size() == 2 && branchedMessages[0].role == "user"
                  && branchedMessages[1].content == "Answer" && branchedMessages[1].meta.isEmpty(),
              "branch copies safe dialogue without tool chain");
        check(core.turns(branchId).isEmpty() && core.events(branchId).isEmpty() && core.usage(branchId).input == 0,
              "branch has independent operational history");
        check(history.appendMessage(branchId, "user", "Branch only", {}) > 0, "append branch message");
        check(core.messages(sourceId).size() == 6 && core.messages(branchId).size() == 3,
              "source and branch messages independent");
        const QString fullBranch = core.branchSession(sourceId);
        check(!fullBranch.isEmpty() && core.messages(fullBranch).size() == 3,
              "default branch includes dialogue through latest message");
        check(core.deleteSession(fullBranch), "delete default branch");
        check(core.renameSession(branchId, "Renamed branch"), "rename branch session");
    }
    {
        wb::Workbench core;
        check(core.open(dataPath), "reopen management database");
        check(core.project(projectId).name == "Renamed" && core.project(projectId).path == QFileInfo(movedPath).canonicalFilePath(),
              "project update persisted");
        check(core.session(branchId).title == "Renamed branch" && core.messages(branchId).size() == 3,
              "branch and title persisted");
        check(core.deleteSession(sourceId), "delete source session");
        check(core.session(sourceId).id.isEmpty() && core.messages(sourceId).isEmpty()
                  && core.turns(sourceId).isEmpty() && core.events(sourceId).isEmpty(),
              "source session dependencies deleted");
        check(core.schedules(projectId).size() == 1 && core.schedules(projectId).first().sourceSessionId.isEmpty(),
              "schedule source detached after session deletion");
        {
            const QString connectionName = "management-detached-run";
            {
                QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
                db.setDatabaseName(dataPath + "/workbench.sqlite");
                check(db.open(), "open schedule run verification");
                {
                    QSqlQuery q(db);
                    q.prepare("SELECT session_id FROM schedule_runs WHERE id=?"); q.addBindValue(runId);
                    check(q.exec() && q.next() && q.value(0).isNull(), "schedule run session detached");
                }
                db.close();
            }
            QSqlDatabase::removeDatabase(connectionName);
        }
        check(core.session(branchId).id == branchId && core.messages(branchId).size() == 3,
              "deleting source keeps branch");
        check(core.deleteProject(projectId), "delete project database records");
        check(core.project(projectId).id.isEmpty() && core.session(branchId).id.isEmpty()
                  && core.schedules(projectId).isEmpty(), "project dependents deleted");
        check(core.project(otherProjectId).id == otherProjectId, "unrelated project preserved");
        check(QFileInfo::exists(movedPath + "/keep.txt"), "project deletion keeps disk files");
    }
    {
        const QString connectionName = "management-verification";
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
            db.setDatabaseName(dataPath + "/workbench.sqlite");
            check(db.open(), "open database for referential verification");
            QSqlQuery q(db);
            check(q.exec("PRAGMA foreign_keys=ON"), "enable verification foreign keys");
            check(q.exec("PRAGMA foreign_key_check") && !q.next(), "no dangling foreign keys");
            const auto countFor = [&db](const QString &sql, const QString &id) {
                QSqlQuery count(db); count.prepare(sql); count.addBindValue(id);
                return count.exec() && count.next() ? count.value(0).toInt() : -1;
            };
            check(countFor("SELECT COUNT(*) FROM usage WHERE session_id=?", sourceId) == 0, "usage removed");
            check(countFor("SELECT COUNT(*) FROM turn_events WHERE turn_id=?", turnId) == 0, "turn events removed");
            check(countFor("SELECT COUNT(*) FROM schedule_runs WHERE id=?", runId) == 0, "schedule runs removed with project");
            db.close();
        }
        QSqlDatabase::removeDatabase(connectionName);
    }
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    testProjectSessionManagement();
    QTemporaryDir temp;
    check(temp.isValid(), "temp directory");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "create project");
    QFile file(projectPath + "/hello.txt");
    check(file.open(QIODevice::WriteOnly), "open file");
    check(file.write("hello") == 5, "write file"); file.close();
    check(wb::Workspace::readFile(projectPath, "hello.txt") == "hello", "read in project");
    check(wb::Workspace::resolvePath(projectPath, "../outside.txt", true).isEmpty(), "reject traversal");
    check(wb::Workspace::readFile(projectPath, "../outside.txt").startsWith("错误："), "reject outside read");

    QString sessionId;
    QString scheduleId;
    QString turnId;
    qint64 eventId = 0;
    {
        wb::Workbench core;
        check(core.open(temp.path() + "/data"), "open database");
        const auto projectId = core.addProject(projectPath);
        check(!projectId.isEmpty(), "add project");
        const auto providerId = core.saveProvider({{}, "Test API", "openai", "http://127.0.0.1:9999/v1", "test-model", "TEST_API_KEY"});
        check(!providerId.isEmpty(), "save provider");
        sessionId = core.addSession(projectId, "test session", providerId);
        check(!sessionId.isEmpty(), "add session");
        const QString defaultBase = core.defaultBasePrompt();
        check(core.basePrompt() == defaultBase && defaultBase.contains("## 任务执行")
                  && defaultBase.contains("## 工具使用") && defaultBase.contains("ask_user"),
              "structured default prompt");
        check(core.setBasePrompt(defaultBase), "select built-in default");
        wb::Store history;
        check(history.open(temp.path() + "/data"), "open history store");
        check(history.basePrompt().isEmpty(), "default prompt is not pinned in settings");
        turnId = history.beginTurn(sessionId, "inspect project");
        check(!turnId.isEmpty(), "begin persistent turn");
        eventId = history.appendEvent(turnId, "itemStarted", {{"itemId", "item-1"}, {"type", "commandExecution"}});
        check(eventId > 0, "append persistent event");
        check(history.finishTurn(turnId, "completed", "done"), "finish persistent turn");
        check(core.setGlobalPrompt("global"), "set global prompt");
        check(core.setProjectPrompt(projectId, "project"), "set project prompt");
        check(core.setBasePrompt("base"), "set base prompt");
        QFile agents(projectPath + "/AGENTS.md"); check(agents.open(QIODevice::WriteOnly), "agents file"); agents.write("agents rule"); agents.close();
        QFile codebuddy(projectPath + "/CODEBUDDY.md"); check(codebuddy.open(QIODevice::WriteOnly), "codebuddy file"); codebuddy.write("codebuddy rule"); codebuddy.close();
        const QString effective = core.effectivePrompt(projectId);
        check(effective.contains("base") && effective.contains("global") && effective.contains("project") && effective.contains("agents rule") && effective.contains("codebuddy rule"), "layered prompt");
        check(effective.startsWith("base") && effective.indexOf("## 本次工作区") < effective.indexOf("## 用户全局规则")
                  && effective.indexOf("## 用户全局规则") < effective.indexOf("## 项目规则"),
              "prompt order");
        check(effective.contains(QDir::toNativeSeparators(projectPath)) && effective.contains("命令解释器"), "workspace context");
        check(core.previewPrompt(projectId, core.basePrompt(), core.globalPrompt(), core.project(projectId).prompt) == effective,
              "prompt preview matches actual system context");
        QFile overrideFile(projectPath + "/AGENTS.override.md");
        check(overrideFile.open(QIODevice::WriteOnly), "override file");
        overrideFile.write("override rule"); overrideFile.close();
        const QString overridden = core.effectivePrompt(projectId);
        check(overridden.contains("override rule") && !overridden.contains("agents rule"), "root instruction override");
        wb::Schedule schedule; schedule.projectId = projectId; schedule.sourceSessionId = sessionId;
        schedule.name = "daily"; schedule.prompt = "inspect"; schedule.providerId = providerId; schedule.intervalMinutes = 60;
        scheduleId = core.addSchedule(schedule);
        check(!scheduleId.isEmpty(), "add linked schedule");
    }
    {
        wb::Workbench core;
        check(core.open(temp.path() + "/data"), "reopen database");
        check(core.session(sessionId).title == "test session", "session persisted");
        wb::Store history;
        check(history.open(temp.path() + "/data"), "reopen history store");
        const auto turns = history.turns(sessionId);
        check(turns.size() == 1 && turns.first().id == turnId && turns.first().status == "completed", "turn persisted");
        const auto events = history.events(sessionId, 0, 1);
        check(events.size() == 1 && events.first().id == eventId && events.first().data.value("itemId") == "item-1", "event persisted");
        check(history.events(sessionId, eventId).isEmpty(), "event pagination cursor");
        check(core.globalPrompt() == "global", "global prompt persisted");
        check(core.basePrompt() == "base", "base prompt persisted");
        check(core.project(core.session(sessionId).projectId).prompt == "project", "project prompt persisted");
        const auto schedules = core.schedules(core.session(sessionId).projectId);
        check(schedules.size() == 1 && schedules.first().id == scheduleId && schedules.first().sourceSessionId == sessionId, "linked schedule persisted");
    }

    wb::Provider openai{{}, "OpenAI", "openai", "https://example.test/v1", "test", {}};
    const QByteArray response = R"({"choices":[{"message":{"content":"ok","tool_calls":[{"id":"c1","function":{"name":"read_file","arguments":"{\"path\":\"hello.txt\"}"}}]}}],"usage":{"prompt_tokens":12,"completion_tokens":4}})";
    const auto parsed = wb::Gateway::parse(openai, response);
    check(parsed.error.isEmpty() && parsed.calls.size() == 1, "parse tool call");
    check(parsed.calls.first().args.value("path") == "hello.txt", "parse tool args");
    check(parsed.inputTokens == 12 && parsed.outputTokens == 4, "parse usage");
    const auto request = wb::Gateway::build(openai, "system", {{1, "s", "user", "hi", {}, ""}}, "secret");
    check(request.url.toString() == "https://example.test/v1/chat/completions", "endpoint");
    check(request.headers.value("Authorization") == "Bearer secret", "key header");
    bool shellDocumented = false;
    for (const auto &tool : request.body.value("tools").toArray()) {
        const auto function = tool.toObject().value("function").toObject();
        if (function.value("name") != "run_command") continue;
        const auto shell = function.value("parameters").toObject().value("properties").toObject().value("shell").toObject();
#ifdef Q_OS_WIN
        shellDocumented = shell.value("enum").toArray().contains("cmd")
                          && shell.value("enum").toArray().contains("powershell");
#else
        shellDocumented = shell.value("enum").toArray().contains("sh");
#endif
    }
    check(shellDocumented, "command shell option exposed to model");
    wb::Provider custom{{}, "Proxy", "openai", "https://example.test/api/chat/completions?version=1", "test", {}};
    check(wb::Gateway::build(custom, "system", {}, {}).url.toString() == custom.url, "full endpoint with query preserved");

    wb::Provider anthropic{{}, "Anthropic", "anthropic", "https://api.example.test/v1", "claude-test", {}};
    const auto anthropicRequest = wb::Gateway::build(anthropic, "system", {{1, "s", "user", "hi", {}, ""}}, "key");
    check(anthropicRequest.url.toString() == "https://api.example.test/v1/messages", "anthropic endpoint");
    check(anthropicRequest.headers.value("x-api-key") == "key", "anthropic key header");
    const auto anthropicNoTools = wb::Gateway::build(anthropic, "system", {}, "key", false, true);
    check(!anthropicNoTools.body.contains("tools") && anthropicNoTools.body.value("max_tokens").toInt() == 4096,
          "tool-free Anthropic agent keeps normal answer budget");
    const auto anthropicResponse = wb::Gateway::parse(anthropic, R"({"content":[{"type":"text","text":"ready"},{"type":"tool_use","id":"t1","name":"read_file","input":{"path":"hello.txt"}}],"usage":{"input_tokens":8,"output_tokens":3}})");
    check(anthropicResponse.error.isEmpty() && anthropicResponse.calls.size() == 1 && anthropicResponse.inputTokens == 8, "anthropic response");

    wb::Provider ollama{{}, "Ollama", "ollama", "http://127.0.0.1:11434", "local-test", {}};
    const auto ollamaRequest = wb::Gateway::build(ollama, "system", {}, {});
    check(ollamaRequest.url.toString() == "http://127.0.0.1:11434/api/chat", "ollama endpoint");
    const auto ollamaNoTools = wb::Gateway::build(ollama, "system", {}, {}, false, true);
    check(!ollamaNoTools.body.contains("tools") && !ollamaNoTools.body.contains("options"),
          "tool-free Ollama agent keeps normal answer budget");
    const auto ollamaResponse = wb::Gateway::parse(ollama, R"({"message":{"role":"assistant","content":"","tool_calls":[{"function":{"name":"list_files","arguments":{}}}]},"prompt_eval_count":5,"eval_count":2})");
    check(ollamaResponse.error.isEmpty() && ollamaResponse.calls.size() == 1 && ollamaResponse.outputTokens == 2, "ollama response");
    const auto probe = wb::Gateway::build(openai, "probe", {}, "secret", false);
    check(!probe.body.contains("tools"), "connection probe omits tools");
    check(wb::Gateway::describeFailure(401, {}, R"({"error":{"message":"invalid key"}})").contains("invalid key"), "readable auth error");
#ifdef Q_OS_WIN
    const QString vaultId = "workbench-test-" + sessionId;
    QString vaultError;
    check(wb::CredentialStore::save(vaultId, "test-secret", &vaultError), "save Windows credential");
    check(wb::CredentialStore::load(vaultId) == "test-secret", "load Windows credential");
    check(wb::CredentialStore::remove(vaultId), "remove Windows credential");
#endif

    return 0;
}
