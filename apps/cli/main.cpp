#include <rpc_client.hpp>
#include "../tui/terminal_session.hpp"
#include "../tui/fullscreen.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTextStream>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
QString takeOption(QStringList &args, const QString &name) {
    const int index = args.indexOf(name);
    if (index < 0) return {};
    if (index + 1 >= args.size()) { args.removeAt(index); return {}; }
    const QString value = args.at(index + 1);
    args.removeAt(index + 1); args.removeAt(index);
    return value;
}
void printHelp(QTextStream &out) {
    out << "Workbench TUI / CLI\n"
        << "  workbench tui                    全屏终端界面\n"
        << "  workbench projects\n"
        << "  workbench project add <directory> [name]\n"
        << "  workbench project rename <project-id> <name>\n"
        << "  workbench project path <project-id> <directory>\n"
        << "  workbench project delete <project-id>\n"
        << "  workbench workflow show <global|project-id>\n"
        << "  workbench workflow preview <global|project-id> <chat|schedule> <prompt>\n"
        << "  workbench workflow save <global|project-id> <json-file>\n"
        << "  workbench capabilities show\n"
        << "  workbench capabilities save <json-file>\n"
        << "  workbench sessions <project-id>\n"
        << "  workbench session new <project-id> [title]\n"
        << "  workbench session rename <session-id> <title>\n"
        << "  workbench session delete <session-id>\n"
        << "  workbench session approval <session-id> [on|off|all]\n"
        << "  workbench session branch <session-id> [title] [--through message-id]\n"
        << "  workbench models\n"
        << "  workbench model add <openai|anthropic|ollama> <name> <url> <model> [key-env]\n"
        << "  workbench model test <provider-id>\n"
        << "  workbench model key <provider-id> <environment-variable>\n"
        << "  workbench prompt base [new-prompt]\n"
        << "  workbench prompt global [new-prompt]\n"
        << "  workbench prompt project <project-id> [new-prompt]\n"
        << "  workbench chat <session-id> [message] [--model provider-id]\n"
        << "  workbench run <directory> <message> [--model provider-id]\n"
        << "  workbench usage <session-id>\n"
        << "  workbench jobs <session-id>\n"
        << "  workbench job <job-id>\n"
        << "  workbench job cancel <job-id>\n"
        << "  workbench runtime\n"
        << "  workbench schedule list [project-id]\n"
        << "  workbench schedule add <project-id> <interval-minutes> <name> <prompt> [--model provider-id]\n"
        << "  workbench schedule run <schedule-id>\n"
        << "  workbench schedule due\n"
        << "Options: --data <directory> starts a private workbenchd; --socket <name> attaches an existing workbenchd\n"
        << "Shared backend: workbenchd serve --socket <name> [--data <directory>]\n";
}
QJsonValue request(RpcClient &client, QTextStream &out, const QString &method,
                   const QJsonObject &params = {}, bool *ok = nullptr) {
    const QJsonObject reply = client.call(method, params);
    const bool success = reply.value("ok").toBool();
    if (ok) *ok = success;
    if (!success) out << "错误: " << reply.value("error").toString() << "\n";
    return reply.value("result");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("Workbench");
    QCoreApplication::setApplicationName("Workbench TUI");
#ifdef Q_OS_WIN
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    QTextStream out(stdout);
    QStringList args = app.arguments().mid(1);
    const QString dataDir = takeOption(args, "--data");
    const QString modelOverride = takeOption(args, "--model");
    const QString socketName = takeOption(args, "--socket");
    if (args.isEmpty()) args << "tui";
    if (args.first() == "help" || args.first() == "--help") {
        printHelp(out); return 0;
    }
    const QString command = args.takeFirst();
    if (command == "serve") {
        out << "后端已独立为 workbenchd；请运行 workbenchd serve --socket <name>。\n";
        return 2;
    }
    RpcClient client;
    if (!(socketName.isEmpty() ? client.startOwned(dataDir) : client.connectTo(socketName))) {
        out << "后端连接失败: " << client.lastError() << "\n";
        if (socketName.isEmpty()) out << "若桌面版或其他前端正使用该数据目录，请启动共享 workbenchd 并使用 --socket <name> 连接。\n";
        return 1;
    }
    const QJsonObject handshake = client.call("initialize");
    if (!handshake.value("ok").toBool()
        || handshake.value("result").toObject().value("protocolVersion").toInt() != 2) {
        out << "后端协议不兼容: " << handshake.value("error").toString() << "\n";
        return 1;
    }
    if (command == "tui") {
        tui::Fullscreen screen(client);
        return screen.run();
    }
    bool ok = false;
    if (command == "projects") {
        const QJsonArray values = request(client, out, "projects", {}, &ok).toArray();
        if (!ok) return 1;
        for (const QJsonValue &value : values) {
            const QJsonObject p = value.toObject();
            out << p.value("id").toString() << "  " << p.value("name").toString()
                << "  " << p.value("path").toString() << "\n";
        }
    } else if (command == "project" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action == "add" && !args.isEmpty()) {
            const QString path = args.takeFirst();
            const QString id = request(client, out, "addProject", {{"path", path}, {"name", args.join(' ')}}, &ok).toString();
            if (!ok) return 1;
            out << "项目: " << id << "\n";
        } else if (action == "rename" && args.size() >= 2) {
            const QString id = args.takeFirst();
            request(client, out, "renameProject", {{"projectId", id}, {"name", args.join(' ')}}, &ok);
            if (!ok) return 1;
            out << "项目已重命名\n";
        } else if (action == "path" && args.size() == 2) {
            request(client, out, "updateProject", {{"projectId", args.at(0)}, {"path", args.at(1)}}, &ok);
            if (!ok) return 1;
            out << "项目目录已更新\n";
        } else if (action == "delete" && args.size() == 1) {
            request(client, out, "deleteProject", {{"projectId", args.first()}}, &ok);
            if (!ok) return 1;
            out << "项目记录已删除；目录文件保留\n";
        } else { printHelp(out); return 2; }
    } else if (command == "workflow" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action == "show" && args.size() == 1) {
            const bool global = args.first() == "global";
            const QJsonObject definition = request(client, out, global ? "getGlobalWorkflow" : "getWorkflow",
                global ? QJsonObject{} : QJsonObject{{"projectId", args.first()}}, &ok).toObject();
            if (!ok) return 1;
            out << QString::fromUtf8(QJsonDocument(definition).toJson(QJsonDocument::Indented));
        } else if (action == "preview" && args.size() >= 3) {
            const QString scope = args.takeFirst();
            const QString trigger = args.takeFirst();
            const QString prompt = args.join(' ').trimmed();
            if (scope.trimmed().isEmpty() || (trigger != "chat" && trigger != "schedule") || prompt.isEmpty()) {
                out << "用法：workbench workflow preview <global|project-id> <chat|schedule> <prompt>\n";
                return 2;
            }
            QJsonObject params{{"trigger", trigger}, {"prompt", prompt}};
            if (scope != "global") params.insert("projectId", scope);
            const auto preview = request(client, out, "previewWorkflow", params, &ok).toObject();
            if (!ok) return 1;
            out << QString::fromUtf8(QJsonDocument(preview).toJson(QJsonDocument::Indented));
        } else if (action == "save" && args.size() == 2) {
            QFile file(args.at(1));
            if (!file.open(QIODevice::ReadOnly)) { out << "无法读取工作流文件: " << file.errorString() << "\n"; return 1; }
            QJsonParseError parseError;
            const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
            if (!document.isObject() || parseError.error != QJsonParseError::NoError) {
                out << "工作流 JSON 无效: " << parseError.errorString() << "\n"; return 2;
            }
            const QJsonObject definition = document.object();
            const int revision = definition.value("revision").toInt(-1);
            if (revision < 0) { out << "工作流文件缺少有效 revision\n"; return 2; }
            const bool global = args.first() == "global";
            const QJsonObject saved = request(client, out, global ? "saveGlobalWorkflow" : "saveWorkflow",
                global ? QJsonObject{{"definition", definition}, {"expectedRevision", revision}}
                       : QJsonObject{{"projectId", args.first()}, {"definition", definition}, {"expectedRevision", revision}}, &ok).toObject();
            if (!ok) return 1;
            out << "工作流已保存，版本 " << saved.value("revision").toInt() << "\n";
        } else { printHelp(out); return 2; }
    } else if (command == "capabilities" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action == "show" && args.isEmpty()) {
            const QJsonObject config = request(client, out, "getCapabilityConfig", {}, &ok).toObject();
            if (!ok) return 1;
            out << QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Indented));
        } else if (action == "save" && args.size() == 1) {
            QFile file(args.first());
            if (!file.open(QIODevice::ReadOnly)) { out << "无法读取能力配置文件: " << file.errorString() << "\n"; return 1; }
            QJsonParseError parseError;
            const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
            if (!document.isObject() || parseError.error != QJsonParseError::NoError) {
                out << "能力配置 JSON 无效: " << parseError.errorString() << "\n"; return 2;
            }
            const QJsonObject config = document.object();
            const int revision = config.value("revision").toInt(-1);
            if (revision < 0) { out << "能力配置文件缺少有效 revision；先运行 capabilities show\n"; return 2; }
            const QJsonObject saved = request(client, out, "saveCapabilityConfig",
                {{"config", config}, {"expectedRevision", revision}}, &ok).toObject();
            if (!ok) return 1;
            out << "能力配置已保存，版本 " << saved.value("revision").toInt() << "\n";
        } else { printHelp(out); return 2; }
    } else if (command == "execution-flow" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action != "show" || args.size() > 1) { printHelp(out); return 2; }
        const QJsonObject flow = request(client, out, "getExecutionFlow",
            args.isEmpty() ? QJsonObject{} : QJsonObject{{"projectId", args.first()}}, &ok).toObject();
        if (!ok) return 1;
        out << QString::fromUtf8(QJsonDocument(flow).toJson(QJsonDocument::Indented));
    } else if (command == "sessions" && !args.isEmpty()) {
        const QJsonArray values = request(client, out, "sessions", {{"projectId", args.first()}}, &ok).toArray();
        if (!ok) return 1;
        for (const QJsonValue &value : values) {
            const QJsonObject s = value.toObject();
            out << s.value("id").toString() << "  " << s.value("title").toString()
                << "  " << s.value("createdAt").toString() << "\n";
        }
    } else if (command == "session" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action == "new" && !args.isEmpty()) {
            const QString projectId = args.takeFirst();
            const QString id = request(client, out, "addSession",
                {{"projectId", projectId}, {"title", args.join(' ')}, {"providerId", modelOverride}}, &ok).toString();
            if (!ok) return 1;
            out << "会话: " << id << "\n";
        } else if (action == "rename" && args.size() >= 2) {
            const QString id = args.takeFirst();
            request(client, out, "renameSession", {{"sessionId", id}, {"title", args.join(' ')}}, &ok);
            if (!ok) return 1;
            out << "会话已重命名\n";
        } else if (action == "delete" && args.size() == 1) {
            request(client, out, "deleteSession", {{"sessionId", args.first()}}, &ok);
            if (!ok) return 1;
            out << "会话已删除\n";
        } else if (action == "approval" && (args.size() == 1 || args.size() == 2)) {
            const QString sessionId = args.first();
            if (args.size() == 2) {
                const QString mode = args.last().trimmed().toLower();
                if (mode != "on" && mode != "off" && mode != "all") { out << "请输入 on、off 或 all。\n"; return 2; }
                request(client, out, mode == "all" ? "setSessionFullAutoApprove" : "setSessionAutoApprove",
                        {{"sessionId", sessionId}, {"enabled", mode != "off"}}, &ok);
                if (!ok) return 1;
            }
            const bool enabled = request(client, out, "sessionAutoApprove", {{"sessionId", sessionId}}, &ok).toBool();
            if (!ok) return 1;
            const bool full = request(client, out, "sessionFullAutoApprove", {{"sessionId", sessionId}}, &ok).toBool();
            if (!ok) return 1;
            out << "本会话审批模式：" << (full ? "一般操作免审批" : enabled ? "普通操作自动批准" : "按风险审批")
                << "；同程序授权忽略参数；系统或软件关键文件的破坏性命令仍需三次确认。\n";
        } else if (action == "branch" && !args.isEmpty()) {
            const QString sourceId = args.takeFirst();
            const bool hasThrough = args.contains("--through");
            const QString throughText = takeOption(args, "--through");
            bool valid = true;
            const qint64 throughId = throughText.isEmpty() ? 0 : throughText.toLongLong(&valid);
            if (!valid || (hasThrough && throughId <= 0)) { out << "消息 ID 无效\n"; return 2; }
            QJsonObject params{{"sessionId", sourceId}, {"title", args.join(' ')}};
            if (hasThrough) params.insert("throughMessageId", throughId);
            const QString id = request(client, out, "branchSession", params, &ok).toString();
            if (!ok) return 1;
            out << "分支会话: " << id << "\n";
        } else { printHelp(out); return 2; }
    } else if (command == "models") {
        const QJsonArray values = request(client, out, "providers", {}, &ok).toArray();
        if (!ok) return 1;
        for (const QJsonValue &value : values) {
            const QJsonObject p = value.toObject();
            const QString source = request(client, out, "keySource", {{"providerId", p.value("id")}}, &ok).toString();
            if (!ok) return 1;
            out << p.value("id").toString() << "  " << p.value("name").toString()
                << "  " << p.value("kind").toString() << "  " << p.value("model").toString()
                << "  " << p.value("url").toString() << "  key:" << source << "\n";
        }
    } else if (command == "model" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action == "add" && args.size() >= 4) {
            const QJsonObject provider{{"kind", args.takeFirst()}, {"name", args.takeFirst()},
                                       {"url", args.takeFirst()}, {"model", args.takeFirst()},
                                       {"keyEnv", args.isEmpty() ? QString() : args.takeFirst()}};
            const QString id = request(client, out, "saveProvider", {{"provider", provider}}, &ok).toString();
            if (!ok) return 1;
            out << "模型连接: " << id << "\n";
        } else if (action == "test" && args.size() == 1) {
            const QString providerId = args.first();
            QEventLoop loop; bool done = false, success = false;
            const auto connection = QObject::connect(&client, &RpcClient::eventReceived, &loop,
                [&](const QString &name, const QJsonObject &data) {
                    if (name != "providerTest" || data.value("providerId").toString() != providerId) return;
                    done = true; success = data.value("success").toBool();
                    out << data.value("message").toString() << "\n"; out.flush(); loop.quit();
                });
            request(client, out, "testProvider", {{"providerId", providerId}}, &ok);
            if (!ok) { QObject::disconnect(connection); return 1; }
            if (!done) loop.exec();
            QObject::disconnect(connection);
            return success ? 0 : 1;
        } else if (action == "key" && args.size() == 2) {
            const QString key = qEnvironmentVariable(args.at(1).toUtf8().constData());
            if (key.isEmpty()) { out << "环境变量为空\n"; return 1; }
            request(client, out, "setProviderKey",
                    {{"providerId", args.at(0)}, {"key", key}, {"persist", true}}, &ok);
            if (!ok) return 1;
            out << "密钥已保存到系统凭据库\n";
        } else { printHelp(out); return 2; }
    } else if (command == "prompt" && !args.isEmpty()) {
        const QString scope = args.takeFirst();
        if (scope != "base" && scope != "global" && scope != "project") { printHelp(out); return 2; }
        QString projectId;
        if (scope == "project") {
            if (args.isEmpty()) { printHelp(out); return 2; }
            projectId = args.takeFirst();
        }
        QJsonObject params{{"scope", scope}, {"projectId", projectId}};
        if (args.isEmpty()) {
            const QString value = request(client, out, "getPrompt", params, &ok).toString();
            if (!ok) return 1;
            out << value << "\n";
        } else {
            params.insert("text", args.join(' '));
            request(client, out, "setPrompt", params, &ok);
            if (!ok) return 1;
        }
    } else if (command == "usage" && args.size() == 1) {
        const QJsonObject usage = request(client, out, "usage", {{"sessionId", args.first()}}, &ok).toObject();
        if (!ok) return 1;
        out << "输入 " << usage.value("input").toInteger() << " / 输出 " << usage.value("output").toInteger()
            << " token" << (usage.value("complete").toBool() ? "" : "（部分未知）") << "\n";
    } else if (command == "budget" && args.size() <= 1) {
        out << "固定模型调用检查点已停用；模型根据任务结果决定何时结束。\n";
        if (!args.isEmpty()) return 2;
    } else if (command == "jobs" && args.size() == 1) {
        const QJsonArray jobs = request(client, out, "jobs", {{"sessionId", args.first()}}, &ok).toArray();
        if (!ok) return 1;
        for (const QJsonValue &value : jobs) {
            const QJsonObject job = value.toObject();
            out << job.value("jobId").toString() << "  " << job.value("status").toString()
                << "  " << job.value("title").toString();
            if (job.value("percent").isDouble()) out << "  " << job.value("percent").toDouble() << "%";
            out << "\n";
        }
    } else if (command == "job" && args.size() == 1) {
        const QJsonObject job = request(client, out, "job", {{"jobId", args.first()}}, &ok).toObject();
        if (!ok) return 1;
        out << job.value("title").toString() << " · " << job.value("status").toString();
        if (job.value("percent").isDouble()) out << " · " << job.value("percent").toDouble() << "%";
        out << "\n" << job.value("stage").toString() << "\n" << job.value("detail").toString()
            << "\n" << job.value("logTail").toString() << "\n";
    } else if (command == "job" && args.size() == 2 && args.first() == "cancel") {
        request(client, out, "cancelJob", {{"jobId", args.last()}}, &ok);
        if (!ok) return 1;
        out << "已请求取消后台任务 " << args.last() << "\n";
    } else if (command == "runtime" && args.isEmpty()) {
        const QJsonObject info = request(client, out, "runtimeInfo", {}, &ok).toObject();
        if (!ok) return 1;
        out << QJsonDocument(info).toJson(QJsonDocument::Indented);
    } else if (command == "schedule" && !args.isEmpty()) {
        const QString action = args.takeFirst();
        if (action == "list" && args.size() <= 1) {
            const QJsonArray values = request(client, out, "schedules",
                {{"projectId", args.isEmpty() ? QString() : args.first()}}, &ok).toArray();
            if (!ok) return 1;
            for (const QJsonValue &value : values) {
                const QJsonObject s = value.toObject();
                out << s.value("id").toString() << "  " << s.value("name").toString()
                    << "  " << s.value("nextAt").toString() << "  "
                    << (s.value("enabled").toBool() ? "启用" : "暂停") << "\n";
            }
        } else if (action == "add" && args.size() >= 4) {
            const QString projectId = args.takeFirst();
            bool valid = false;
            const int intervalMinutes = args.takeFirst().toInt(&valid);
            if (!valid || intervalMinutes <= 0) { out << "运行间隔必须为正整数分钟\n"; return 2; }
            const QString name = args.takeFirst();
            const QString prompt = args.join(' ');
            QString providerId = modelOverride;
            if (providerId.isEmpty()) {
                const QJsonArray providers = request(client, out, "providers", {}, &ok).toArray();
                if (!ok) return 1;
                if (!providers.isEmpty()) providerId = providers.first().toObject().value("id").toString();
            }
            const QString id = request(client, out, "addSchedule",
                {{"projectId", projectId}, {"intervalMinutes", intervalMinutes}, {"name", name},
                 {"prompt", prompt}, {"providerId", providerId}}, &ok).toString();
            if (!ok) return 1;
            out << "定时任务: " << id << "\n";
        } else if (action == "run" && args.size() == 1) {
            return tui::runTurn(client, {}, "runSchedule", {{"id", args.first()}, {"force", true}},
                                &tui::stdinPump(), out);
        } else if (action == "due" && args.isEmpty()) {
            const QJsonArray due = request(client, out, "dueSchedules", {}, &ok).toArray();
            if (!ok) return 1;
            bool anyFailed = false;
            for (const QJsonValue &value : due) {
                const QJsonObject schedule = value.toObject();
                out << "运行 " << schedule.value("name").toString() << "\n"; out.flush();
                if (tui::runTurn(client, {}, "runSchedule",
                        {{"id", schedule.value("id")}, {"force", false}, {"unattended", true}},
                        nullptr, out) != 0) anyFailed = true;
            }
            return anyFailed ? 1 : 0;
        } else { printHelp(out); return 2; }
    } else if (command == "chat" && !args.isEmpty()) {
        const QString sessionId = args.takeFirst();
        const QJsonObject session = request(client, out, "session", {{"id", sessionId}}, &ok).toObject();
        if (!ok) return 1;
        if (session.value("id").toString().isEmpty()) { out << "会话不存在\n"; return 1; }
        tui::InputPump &input = tui::stdinPump();
        if (!args.isEmpty())
            return tui::runTurn(client, sessionId, "start",
                {{"sessionId", sessionId}, {"prompt", args.join(' ')}, {"providerId", modelOverride}}, &input, out);
        out << "交互会话 " << sessionId << "；输入 /exit 退出。\n";
        while (true) {
            out << "你> "; out.flush();
            const QString line = input.readLine();
            if (line.isNull() || line.trimmed() == "/exit") break;
            if (line.trimmed().isEmpty()) continue;
            if (line.trimmed().startsWith("/approval ")) {
                const QString mode = line.trimmed().mid(10).trimmed().toLower();
                if (mode != "on" && mode != "off") { out << "请输入 /approval on 或 /approval off。\n"; continue; }
                request(client, out, "setSessionAutoApprove",
                        {{"sessionId", sessionId}, {"enabled", mode == "on"}}, &ok);
                if (!ok) continue;
                out << (mode == "on" ? "本会话自动批准普通操作已开启。\n" : "本会话自动批准已关闭。\n");
                continue;
            }
            bool exitChat = false;
            tui::runTurn(client, sessionId, "start",
                {{"sessionId", sessionId}, {"prompt", line}, {"providerId", modelOverride}},
                &input, out, &exitChat);
            if (exitChat) break;
        }
    } else if (command == "run" && args.size() >= 2) {
        const QString path = args.takeFirst();
        const QString prompt = args.join(' ');
        const QString projectId = request(client, out, "addProject", {{"path", path}}, &ok).toString();
        if (!ok) return 1;
        const QString sessionId = request(client, out, "addSession",
            {{"projectId", projectId}, {"title", prompt.left(50)}, {"providerId", modelOverride}}, &ok).toString();
        if (!ok) return 1;
        out << "项目: " << projectId << "\n会话: " << sessionId << "\n"; out.flush();
        return tui::runTurn(client, sessionId, "start",
            {{"sessionId", sessionId}, {"prompt", prompt}, {"providerId", modelOverride}},
            &tui::stdinPump(), out);
    } else {
        printHelp(out); return 2;
    }
    out.flush();
    return 0;
}
