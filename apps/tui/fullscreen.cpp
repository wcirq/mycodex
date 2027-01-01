#include "fullscreen.hpp"
#include "cells.hpp"

#include <QDir>
#include <QFileInfo>

namespace tui {
namespace {
QString joinedStrings(const QJsonArray &array) {
    QStringList items;
    for (const auto &item : array) items << item.toString();
    return items.join(QStringLiteral("、"));
}
} // namespace

Fullscreen::Fullscreen(RpcClient &client, const QString &modelOverride)
    : client_(client), defaultProvider_(modelOverride) {
    s_.color = qEnvironmentVariableIsEmpty("NO_COLOR");
    const auto background = qEnvironmentVariable("COLORFGBG").section(';',-1).toInt();
    s_.light = background == 7 || background == 15;
    connect(&client_, &RpcClient::eventReceived, this, &Fullscreen::onEvent);
    copyHint_.setSingleShot(true);
    connect(&copyHint_, &QTimer::timeout, this, [this]() { dirty_ = true; });
    // Events can arrive in the middle of a synchronous RPC. Refresh only after
    // returning to the event loop, coalescing messages from the same step.
    reload_.setSingleShot(true);
    connect(&reload_, &QTimer::timeout, this, [this]() {
        refreshNavigation();
        refreshMessages();
        refreshActive();
    });
}

void Fullscreen::notice(const QString &text, bool error) {
    s_.status = text.simplified();
    s_.error = error;
    dirty_ = true;
}

bool Fullscreen::succeeded(const QJsonObject &reply) {
    if (reply.value("ok").toBool()) return true;
    notice(reply.value("error").toString("后端请求失败"),true);
    return false;
}

void Fullscreen::onEvent(const QString &name, const QJsonObject &data) {
    const auto id = data.value("sessionId").toString();
    if (name == "changed" || name == "turnStarted" || name == "turnCompleted"
        || name == "approval" || (name == "itemCompleted" && data.value("type") == "tool")) {
        if (!reload_.isActive()) reload_.start(140);
    }
    if (id.isEmpty() || id != sessionId_) return;
    if (name == "turnStarted") {
        turnId_ = data.value("turnId").toString();
        s_.active = true;
        s_.live.clear();
        notice("正在运行工作流");
    } else if (name == "workflowRoute") {
        notice("工作流 · " + data.value("routeName").toString() + " · " + data.value("reason").toString());
    } else if (name == "itemStarted") {
        const auto detail = data.value("data").toObject();
        if (data.value("type") == "assistant") {
            s_.live.clear();
            s_.calls = detail.value("step").toInt(s_.calls);
        } else if (data.value("type") == "tool") {
            notice("正在调用  " + detail.value("sourceName").toString(detail.value("name").toString()));
        }
    } else if (name == "itemCompleted" && data.value("type") == "assistant") {
        s_.live.clear();
        if (!reload_.isActive()) reload_.start(40);
    } else if (name == "assistantDelta") s_.live += data.value("text").toString();
    else if (name == "toolDelta") notice("工具  " + data.value("text").toString().simplified().left(160));
    else if (name == "approval") setPending(data);
    else if (name == "turnCompleted") {
        s_.active = false;
        s_.live.clear();
        setPending({});
        const auto status = data.value("status").toString();
        const auto reason = data.value("reason").toString();
        notice(status == "completed" ? "本轮已完成" : reason.isEmpty() ? status : reason, status == "failed");
        turnId_.clear();
    } else if (name == "status" && s_.active && !s_.reviewing()) notice(data.value("text").toString());
    else return;
    dirty_ = true;
}

void Fullscreen::setPending(const QJsonObject &pending) {
    const bool newItem = pending.value("itemId") != s_.pending.value("itemId")
        || pending.value("name").toString() != s_.pending.value("name").toString()
        || pending.value("confirmationStep").toInt() != s_.pending.value("confirmationStep").toInt();
    if (newItem && s_.question()) setInput(beforeQuestion_.text,beforeQuestion_.cursor);
    s_.pending = pending;
    if (!newItem) return;
    approvalVisible_ = false;
    s_.scroll = 0;
    if (s_.reviewing()) {
        if (s_.question()) {
            beforeQuestion_ = {s_.input,s_.cursor};
            setInput({});
        }
        s_.page = Page::Chat;
        notice({});
    }
}

void Fullscreen::refreshModels() {
    const auto response = client_.call("providers");
    if (!succeeded(response)) return;
    const auto selected = s_.models.value(s_.modelIndex).id;
    s_.models.clear();
    for (const auto &value : response.value("result").toArray()) {
        const auto p = value.toObject();
        const auto modes = p.value("modalities").toArray();
        const auto tag = modes.contains("video") ? "视频" : modes.contains("image") ? "图文" : "文本";
        s_.models.append({p.value("name").toString(),p.value("id").toString(),
                          p.value("model").toString().trimmed(),tag,p.value("enabled").toBool(true)});
    }
    s_.modelIndex = 0;
    for (int i=0; i<s_.models.size(); ++i)
        if (s_.models.at(i).id == selected) s_.modelIndex = i;
}

void Fullscreen::refreshNavigation(const QString &focusKey) {
    const auto oldKey = s_.selected().key();
    const auto navKey = s_.nav ? s_.entries.value(s_.navigation().value(s_.navIndex,-1)).key() : QString();
    const auto projects = client_.call("projects");
    if (!succeeded(projects)) return;
    refreshModels();
    QHash<QString,int> activity;
    const auto tasks = client_.call("activeTasks").value("result").toArray();
    for (const auto &value : tasks) {
        const auto task = value.toObject();
        const auto project = "project:" + task.value("projectId").toString();
        const int state = task.value("pendingName").toString().isEmpty() ? 1 : 2;
        activity.insert(task.value("sessionId").toString(),state);
        activity.insert(project,qMax(state,activity.value(project)));
    }
    QVector<Entry> rows;
    for (const auto &value : projects.value("result").toArray()) {
        const auto project = value.toObject();
        const auto id = project.value("id").toString();
        const auto name = project.value("name").toString();
        const auto path = QDir::fromNativeSeparators(project.value("path").toString());
        rows.append({name,id,{},{},name,path,activity.value("project:"+id)});
        const auto sessions = client_.call("sessions",{{"projectId",id}});
        if (!succeeded(sessions)) return;
        for (const auto &v : sessions.value("result").toArray()) {
            const auto session = v.toObject();
            const auto sid = session.value("id").toString();
            rows.append({session.value("title").toString(),id,sid,session.value("providerId").toString(),
                         name,path,activity.value(sid)});
        }
    }
    s_.entries = std::move(rows);
    const auto find = [this](const QString &key) {
        for (int i=0; i<s_.entries.size(); ++i) if (s_.entries.at(i).key() == key) return i;
        return -1;
    };
    s_.current = find(oldKey);
    const int target = focusKey.isEmpty() ? -1 : find(focusKey);
    if (target >= 0) select(target);
    else if (s_.current < 0 && (!s_.entries.isEmpty() || !projectId_.isEmpty())) select(s_.entries.isEmpty() ? -1 : 0);
    else if (s_.nav) s_.navIndex = qMax(0,int(s_.navigation().indexOf(find(navKey))));
    dirty_ = true;
}

void Fullscreen::select(int index) {
    const auto oldKey = sessionId_.isEmpty() ? "project:"+projectId_ : sessionId_;
    if (s_.question())
        drafts_.insert("question:"+sessionId_+":"+s_.pending.value("itemId").toString(),{s_.input,s_.cursor});
    setPending({});
    drafts_.insert(oldKey,{s_.input,s_.cursor});
    s_.current = index;
    s_.navTop = -1;
    s_.toggled.clear();
    s_.anchorGroup = -1;
    s_.nav = false;
    s_.filter.clear();
    s_.page = Page::Chat;
    s_.scroll = 0;
    s_.messages = {};
    s_.history = {};
    s_.live.clear();
    const auto entry = s_.selected();
    projectId_ = entry.projectId;
    sessionId_ = entry.sessionId;
    const auto draft = drafts_.take(entry.key());
    setInput(draft.text,draft.cursor);
    s_.provider = modelChoices_.value(entry.key(),defaultProvider_.isEmpty() ? entry.providerId : defaultProvider_);
    if (s_.provider.isEmpty())
        for (const auto &model : s_.models) if (model.ready()) { s_.provider = model.id; break; }
    notice({});
    refreshMessages();
    refreshActive();
    if (s_.question()) {
        const auto answer = drafts_.take("question:"+sessionId_+":"+s_.pending.value("itemId").toString());
        setInput(answer.text,answer.cursor);
    }
}

void Fullscreen::refreshMessages() {
    s_.tokensIn = s_.tokensOut = 0;
    s_.usageComplete = true;
    if (sessionId_.isEmpty()) return;
    const QJsonObject params{{"sessionId",sessionId_}};
    const auto reply = client_.call("messages",params);
    if (!succeeded(reply)) return;
    s_.messages = reply.value("result").toArray();
    const auto usage = client_.call("usage",params).value("result").toObject();
    s_.tokensIn = usage.value("input").toInteger();
    s_.tokensOut = usage.value("output").toInteger();
    s_.usageComplete = usage.value("complete").toBool(true);
    dirty_ = true;
}

void Fullscreen::refreshActive() {
    const QJsonObject params{{"sessionId",sessionId_}};
    QJsonObject state;
    if (!sessionId_.isEmpty()) {
        const auto reply = client_.call("active",params);
        if (!succeeded(reply)) return;
        state = reply.value("result").toObject();
    }
    s_.active = state.value("busy").toBool();
    turnId_ = state.value("turnId").toString();
    s_.runningProvider = state.value("providerId").toString();
    setPending(state.value("pending").toObject());
    s_.calls = state.value("modelCallsUsed").toInt();
    const auto granted = [&](const QString &key) {
        if (sessionId_.isEmpty()) return false;
        return state.contains(key) ? state.value(key).toBool() : client_.call(key,params).value("result").toBool();
    };
    s_.approval = granted("sessionFullAutoApprove") ? 3 : granted("sessionAutoApprove") ? 2
                : state.value("autoApproveTurn").toBool() ? 1 : 0;
    dirty_ = true;
}

void Fullscreen::showHelp() {
    s_.page = Page::Report;
    s_.reportTitle = "快捷键与命令";
    s_.scroll = 0;
    s_.report = {
        {"项目与对话",Tone::Accent},
        {"Tab / Ctrl+K   打开导航，输入名称或路径筛选，↑↓ 选择，Enter 打开"},
        {"Ctrl+B         显示或隐藏侧栏     Ctrl+N  新对话"},
        {"Ctrl+P         选择模型           Ctrl+L  刷新"},
        {"*  运行中     !  等待确认或回答",Tone::Muted},
        {}, {"输入与阅读",Tone::Accent},
        {"Enter          发送或补充任务     Ctrl+J  换行"},
        {"← → / Home / End  移动光标        Ctrl+U  清空输入"},
        {"↑↓ / PgUp / PgDn  滚动与翻页      Ctrl+R  展开或折叠工具过程"},
        {"鼠标操作",Tone::Accent},
        {"单击项目、对话或底部模型名切换，点击工具摘要单独展开或收起"},
        {"滚轮滚动所在区域，点击输入框定位光标"},
        {"拖选后按 Ctrl+C、右键或点击底部复制，Esc 取消选区"},
        {"Ctrl+C         无选区时停止当前任务，当前会话空闲时退出"},
        {"Esc            返回对话或收起建议，保留草稿"},
        {}, {"命令   输入 / 后用 ↑↓ 选择，Tab 补全",Tone::Accent}
    };
    for (const auto &c : commands("/")) s_.report.append({c.name.leftJustified(17,' ')+c.hint});
    s_.report.append({"/model <连接 ID> 按 ID 切换模型"});
    s_.report.append({"审批选项以当前请求为准，关键文件破坏性操作仍需三次确认。",Tone::Warning});
}

void Fullscreen::showModels() {
    refreshModels();
    s_.page = Page::Models;
    s_.modelIndex = 0;
    for (int i=0; i<s_.models.size(); ++i)
        if (s_.models.at(i).id == s_.provider) s_.modelIndex = i;
    notice({});
}

bool Fullscreen::chooseModel(int index) {
    const auto model = s_.models.value(index);
    if (!model.ready()) {
        notice("模型不可用，请在能力中心检查模型连接",true);
        return false;
    }
    s_.provider = model.id;
    if (projectId_.isEmpty()) defaultProvider_ = model.id;
    else modelChoices_.insert(s_.selected().key(),model.id);
    s_.page = Page::Chat;
    notice("下一轮使用  " + model.label());
    return true;
}

void Fullscreen::showWorkflow(const QString &mode) {
    s_.report.clear();
    s_.reportTitle = mode == "trace" ? "工作流 · 最近一轮" : mode == "tools" ? "工作流 · 工具" : "工作流";
    auto append = [&](const QString &text) {
        s_.report.append({text,text.startsWith("  ") ? Tone::Normal : Tone::Accent});
    };
    if (mode == "trace") {
        if (sessionId_.isEmpty()) { notice("请先选择一个会话",true); return; }
        const auto turns = client_.call("turns", {{"sessionId",sessionId_}});
        if (!turns.value("ok").toBool()) { notice(turns.value("error").toString(),true); return; }
        const auto list = turns.value("result").toArray();
        if (list.isEmpty()) { notice("该会话还没有运行记录",true); return; }
        const auto turn = list.last().toObject();
        const auto id = turn.value("id").toString();
        append("工作流 · 最近一轮 · " + turn.value("prompt").toString().simplified().left(100));
        qint64 cursor = 0;
        constexpr int pageSize = 200;
        while (true) {
            const auto response = client_.call("events", {{"sessionId",sessionId_}, {"turnId",id},
                                                {"afterId",cursor}, {"limit",pageSize}});
            if (!response.value("ok").toBool()) { notice(response.value("error").toString(),true); return; }
            const auto events = response.value("result").toArray();
            for (const auto &entry : events) {
                const auto event = entry.toObject();
                if (event.value("turnId") != id) continue;
                const auto type = event.value("type").toString();
                const auto data = event.value("data").toObject();
                if (type == "agent.started") {
                    const auto node = data.value("nodeType").toString();
                    const QString kind = node == "condition" ? "判断" : node == "loop" ? "循环" : "智能体";
                    append(QString("%1 · %2 · 第 %3 次").arg(kind, data.value("agentName").toString()).arg(data.value("visit").toInt(1)));
                } else if (type == "workflow.skipped") {
                    append("  跳过 · " + data.value("nodeId").toString() + " · " + data.value("reason").toString());
                } else if (type == "workflow.transition") {
                    auto label = data.value("label").toString();
                    if (label.isEmpty()) label = data.value("port").toString();
                    if (label == "next") label = "下一步";
                    const auto reason = data.value("reason").toString();
                    append(QString("  %1 → %2  %3").arg(label,data.value("to").toString(),reason));
                } else if (type == "item.started" && data.value("type") == "question") {
                    append("  向用户提问 · " + data.value("arguments").toObject().value("question").toString());
                } else if (type == "item.started" && data.value("type") == "tool") {
                    append("  工具 · " + data.value("sourceName").toString(data.value("name").toString()));
                }
            }
            if (events.size() < pageSize) break;
            const auto next = events.last().toObject().value("id").toInteger();
            if (next <= cursor) break;
            cursor = next;
        }
        const auto status = turn.value("status").toString();
        append("本轮状态 · " + (status == "completed" ? QString("已完成") : status == "running" ? QString("运行中")
              : status == "failed" ? QString("失败") : status == "cancelled" ? QString("已取消") : status));
        return;
    }
    QJsonObject params;
    if (!projectId_.isEmpty()) params.insert("projectId", projectId_);
    const bool toolsOnly = !mode.isEmpty();
    if (toolsOnly) params.insert("trigger","chat");
    const auto reply = client_.call(toolsOnly ? "previewWorkflow" : projectId_.isEmpty() ? "getGlobalWorkflow" : "getWorkflow", params);
    if (!reply.value("ok").toBool()) { notice(reply.value("error").toString(),true); return; }
    const auto flow = reply.value("result").toObject();
    append(QString("工作流 · 版本 %1 · 规则版本 %2").arg(flow.value("revision").toInt()).arg(flow.value("ruleRevision").toInt()));
    if (toolsOnly) {
        append("能力检查 · 仅列出各智能体可用工具，发送任务后由模型判断分支");
        for (const auto &entry : flow.value("agents").toArray()) {
            const auto agent = entry.toObject();
            const auto tools = joinedStrings(agent.value("capabilityIds").toArray());
            append(QString("  %1 · %2").arg(agent.value("name").toString(), tools.isEmpty() ? QString("无可用工具") : tools));
        }
        append("未发送示例，未调用模型或工具 · ↑↓ 滚动");
        return;
    }
    const auto nodes = flow.value("nodes").toArray();
    const auto edges = flow.value("edges").toArray();
    QHash<QString,QString> titles;
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        const auto id = node.value("id").toString();
        titles.insert(id,node.value("name").toString(id));
    }
    for (const auto &entry : nodes) {
        const auto node = entry.toObject();
        const auto id = node.value("id").toString();
        const auto type = node.value("type").toString();
        const QString kind = type == "start" ? "开始" : type == "end" ? "结束" : type == "condition" ? "模型判断"
            : type == "loop" ? QString("循环 · 最多 %1 次").arg(node.value("maxIterations").toInt())
            : node.value("enabled").toBool(true) ? "智能体" : "停用";
        append(QString("[%1] %2  (%3)").arg(kind,titles.value(id),id));
        if (type == "condition" || type == "loop") append("  " + node.value("prompt").toString());
        for (const auto &value : edges) {
            const auto edge = value.toObject();
            if (edge.value("from") != id) continue;
            const auto trigger = edge.value("trigger").toString();
            const auto port = edge.value("port").toString();
            QString label = edge.value("label").toString();
            if (label.isEmpty()) label = port == "body" ? "继续" : port == "exit" ? "退出" : "下一步";
            if (trigger == "chat" || trigger == "schedule") label.prepend(trigger == "chat" ? "对话 · " : "定时 · ");
            if (!edge.value("enabled").toBool(true)) label.prepend("停用 · ");
            append(QString("  %1 → %2").arg(label,titles.value(edge.value("to").toString())));
        }
    }
    append("/flow tools 检查能力 · /flow trace 查看最近一轮 · ↑↓ 滚动");
}

bool Fullscreen::newSession(bool withInput) {
    const auto row = s_.nav ? s_.navigation().value(s_.navIndex,-1) : s_.current;
    const auto entry = s_.entries.value(row);
    if (entry.projectId.isEmpty()) {
        notice("请先用 /project <目录> 添加项目，或选择已有项目",true);
        return false;
    }
    const auto provider = entry.projectId == projectId_ ? s_.provider
        : modelChoices_.value(entry.key(),defaultProvider_.isEmpty() ? entry.providerId : defaultProvider_);
    const auto reply = client_.call("addSession",{{"projectId",entry.projectId},{"title","新对话"},{"providerId",provider}});
    if (!succeeded(reply)) return false;
    const auto id = reply.value("result").toString();
    const Draft draft{s_.input,s_.cursor};
    if (withInput) setInput({});
    if (!provider.isEmpty()) modelChoices_.insert(id,provider);
    refreshNavigation(id);
    if (withInput) setInput(draft.text,draft.cursor);
    if (sessionId_ != id || id.isEmpty()) {
        notice("未能打开新对话，请按 Ctrl+L 刷新",true);
        return false;
    }
    notice("新对话已创建");
    return true;
}

void Fullscreen::stop() {
    if (!s_.active || turnId_.isEmpty()) { notice("当前对话没有运行中的任务"); return; }
    const auto reply = client_.call("interrupt",{{"turnId",turnId_}});
    if (succeeded(reply) && s_.active) notice("正在停止当前任务");
}

void Fullscreen::submit() {
    const auto value = s_.input.trimmed();
    if (value.isEmpty()) return;
    if (value == "/stop") { setInput({}); stop(); return; }
    if (s_.question()) {
        const auto reply = client_.call("answerQuestion",{{"turnId",turnId_},{"answer",value}});
        if (succeeded(reply)) {
            refreshActive();
            if (!s_.reviewing()) notice("已提交回答");
        }
        return;
    }
    if (value == "/quit" || value == "/exit") { loop_.quit(); return; }
    if (value == "/help") showHelp();
    else if (value == "/models" || value == "/model") showModels();
    else if (value == "/new") {
        setInput({});
        newSession(false);
        return;
    } else if (value == "/project" || value == "/approval") {
        setInput(value+" ");
        notice(value == "/project" ? "在命令后输入项目目录" : "off 按风险审批  on 自动批准  all 一般操作免审批");
        return;
    } else if (value.startsWith("/project ")) {
        auto path = value.mid(9).trimmed();
        if (path.size() >= 2 && path.front() == path.back() && (path.front() == '"' || path.front() == '\''))
            path = path.mid(1,path.size()-2);
        path = QDir::fromNativeSeparators(path);
        if (path == "~" || path.startsWith("~/")) path.replace(0,1,QDir::homePath());
        if (path.isEmpty()) { notice("请输入项目目录",true); return; }
        const auto reply = client_.call("addProject",{{"path",QFileInfo(path).absoluteFilePath()}});
        if (!succeeded(reply)) return;
        setInput({});
        refreshNavigation("project:"+reply.value("result").toString());
        notice("项目已打开，输入任务即可开始");
        return;
    } else if (value.startsWith("/model ")) {
        const auto id = value.mid(7).trimmed();
        refreshModels();
        int index = 0;
        while (index < s_.models.size() && s_.models.at(index).id != id) ++index;
        if (!chooseModel(index)) return;
    } else if (value == "/theme") {
        s_.light = !s_.light;
        notice(!s_.color ? "NO_COLOR 已禁用颜色" : s_.light ? "已切换到浅色" : "已切换到深色");
    } else if (value == "/steps") {
        s_.toggleSteps();
        notice(s_.expanded ? "已展开工具过程" : "已折叠工具过程");
    } else if (value == "/capabilities") {
        const auto reply = client_.call("getCapabilityConfig");
        if (!succeeded(reply)) return;
        const auto config = reply.value("result").toObject();
        s_.reportTitle = QString("能力中心 · 版本 %1").arg(config.value("revision").toInt());
        s_.report = {{"可在桌面版能力中心或 CLI capabilities show/save 管理",Tone::Muted},{}};
        for (const auto &entry : config.value("sources").toArray()) {
            const auto source = entry.toObject();
            const bool enabled = source.value("enabled").toBool();
            s_.report.append({QString("%1  %2  ·  %3").arg(enabled ? "启用" : "停用",
                source.value("name").toString(),source.value("kind").toString()),enabled ? Tone::Normal : Tone::Muted});
        }
        s_.page = Page::Report;
    } else if (value == "/flow" || value == "/flow tools" || value == "/flow trace") {
        notice({});
        showWorkflow(value.mid(5).trimmed());
        if (s_.error) return;
        s_.page = Page::Report;
    } else if (value.startsWith("/approval ")) {
        const auto mode = value.mid(10).trimmed().toLower();
        if (sessionId_.isEmpty()) { notice("请先选择会话",true); return; }
        if (mode != "on" && mode != "off" && mode != "all") { notice("可选 off / on / all",true); return; }
        const auto reply = client_.call(mode == "all" ? "setSessionFullAutoApprove" : "setSessionAutoApprove",
                                         {{"sessionId",sessionId_},{"enabled",mode!="off"}});
        if (!succeeded(reply)) return;
        refreshActive();
        notice("会话授权已更新，关键文件破坏性操作仍需三次确认");
    } else {
        if (sessionId_.isEmpty() && !newSession(true)) return;
        // Clear before the RPC so that an immediate question saves the correct draft.
        const Draft draft{s_.input,s_.cursor};
        setInput({});
        const bool steering = s_.active;
        const auto reply = steering
            ? client_.call("steer",{{"sessionId",sessionId_},{"turnId",turnId_},{"text",value}})
            : client_.call("start",{{"sessionId",sessionId_},{"prompt",value},{"providerId",s_.provider}});
        if (!succeeded(reply)) { setInput(draft.text,draft.cursor); return; }
        if (steering) notice("补充指示已加入当前任务");
        else if (s_.messages.isEmpty() && s_.selected().title == "新对话") {
            // Match the desktop convention without renaming an existing conversation.
            auto title = value.simplified();
            if (title.size() > 40) title.truncate(cells::previous(title,41));
            succeeded(client_.call("renameSession",{{"sessionId",sessionId_},{"title",title}}));
        }
        refreshMessages();
        refreshActive();
        s_.scroll = 0;
        return;
    }
    if (s_.page == Page::Report) s_.scroll = 0;
    setInput({});
}

void Fullscreen::approve(QChar choice) {
    if (!approvalVisible_ || !QString("01234").contains(choice)) return;
    const auto &p = s_.pending;
    const auto name = p.value("name").toString();
    const bool once = name == "external_source" || p.value("confirmationTotal").toInt() > 0;
    const bool scope = name == "run_command" || name == "start_background_job"
        || (!p.value("requiresExplicitApproval").toBool() && name != "file_conflict" && name != "command_conflict");
    if ((once && choice != '1' && choice != '0') || (!scope && (choice == '2' || choice == '3'))) {
        notice("此操作需要单独确认，请使用下方列出的按键",true);
        return;
    }
    const auto method = choice == '2' ? "approveTurn" : choice == '3' ? "approveSession"
                      : choice == '4' ? "approveSessionAll" : "approve";
    QJsonObject args{{"turnId",turnId_}};
    if (choice == '1' || choice == '0') args.insert("accepted",choice == '1');
    // Repeated key events must never confirm a prompt that has not been painted.
    approvalVisible_ = false;
    const auto reply = client_.call(method,args);
    if (succeeded(reply)) {
        refreshActive();
        if (!s_.reviewing()) notice(choice == '0' ? "已拒绝" : "已确认");
    }
}

void Fullscreen::setInput(const QString &text, int cursor) {
    s_.input = text;
    s_.cursor = cursor < 0 ? int(text.size()) : qMin(cursor,int(text.size()));
    s_.commandIndex = 0;
    s_.dismissSuggestions = false;
    dirty_ = true;
}

void Fullscreen::insertText(const QString &text) {
    if (s_.nav) {
        s_.filter += QString(text).replace('\n',' ');
        s_.navIndex = 0;
    } else {
        s_.input.insert(s_.cursor,text);
        s_.cursor += text.size();
        s_.commandIndex = 0;
        s_.dismissSuggestions = false;
    }
    dirty_ = true;
}

void Fullscreen::key(int code, const QString &text) {
    dirty_ = true;
    copyHint_.stop();
    if (selection_.active() || downX_ >= 0) {
        if (code == 3 && selection_.active()) { copySelection(); return; }
        clearSelection();
        if (code == 27) return;
    }
    if (code == 3) {
        if (s_.active) stop();
        else loop_.quit();
        return;
    }
    if (code == 12) { previous_ = {}; reload_.start(0); return; } // Ctrl+L
    if (previous_.columns < 29 || previous_.rows.size() < 9) return;
    const int direction = code == Up || code == PageUp ? -1 : code == Down || code == PageDown ? 1 : 0;
    const int jump = direction * ((code == PageUp || code == PageDown) ? s_.pageRows : 1);
    const auto move = [&](int index, int size) {
        const int last = qMax(0,size-1);
        return code == Home ? 0 : code == End ? last : qBound(0,index+jump,last);
    };
    if (s_.nav) {
        s_.navTop = -1;
        const auto rows = s_.navigation();
        if (code == 27 || code == 9 || code == 11) {
            s_.nav = false;
            s_.filter.clear();
        } else if (code == 13 && !rows.isEmpty()) select(rows.at(s_.navIndex));
        else if (code == 14) newSession(false);
        else if (code == 8 || code == 21) {
            s_.filter.truncate(code == 21 ? 0 : cells::previous(s_.filter,s_.filter.size()));
            s_.navIndex = 0;
        } else if (!text.isEmpty()) insertText(text);
        else s_.navIndex = move(s_.navIndex,rows.size());
        return;
    }
    if (s_.page != Page::Chat && code == 27) {
        s_.page = Page::Chat;
        s_.scroll = 0;
        notice({});
        return;
    }
    if (s_.page == Page::Models) {
        if (code == 13) chooseModel(s_.modelIndex);
        else if (code == 16) s_.page = Page::Chat;
        else {
            s_.modelIndex = move(s_.modelIndex,s_.models.size());
            notice({});
        }
        return;
    }
    if (s_.page == Page::Report) {
        s_.scroll = move(s_.scroll,100000000);
        return;
    }
    const auto suggested = s_.suggestions();
    if (!suggested.isEmpty()) {
        if (code == 27) { s_.dismissSuggestions = true; return; }
        if (direction) { s_.commandIndex = move(s_.commandIndex,suggested.size()); return; }
        if (code == 9 || code == 13) {
            const auto name = suggested.value(s_.commandIndex).name;
            setInput(name);
            if (code == 13 && !name.endsWith(' ')) submit();
            else s_.dismissSuggestions = true;
            return;
        }
    }
    if (code == 9 || code == 11) { // Tab / Ctrl+K
        s_.navTop = -1;
        s_.nav = true;
        s_.filter.clear();
        s_.navIndex = qMax(0,s_.current);
        return;
    }
    if (code == 2) { s_.sidebar = !s_.sidebar; return; }
    if (direction) {
        const bool fromTop = s_.reviewing() || (s_.messages.isEmpty() && s_.live.isEmpty() && !s_.active);
        s_.scroll = qMax(0,s_.scroll + (fromTop ? jump : -jump));
        return;
    }
    if (s_.reviewing() && !s_.question()) {
        if (!text.isEmpty()) approve(text.front());
        else if (code == Home || code == End) s_.scroll = move(s_.scroll,100000000);
        return;
    }
    if (!s_.reviewing()) {
        if (code == 14) { newSession(false); return; }
        if (code == 16) { showModels(); return; }
        if (code == Help) { showHelp(); return; }
        if (code == 18) {
            s_.toggleSteps();
            notice(s_.expanded ? "已展开工具过程" : "已折叠工具过程");
            return;
        }
    }
    if (code == 13) submit();
    else if (code == 21) setInput({});
    else if (code == 10) insertText("\n");
    else if (code == Home) s_.cursor = 0;
    else if (code == End) s_.cursor = s_.input.size();
    else if (code == Left) s_.cursor = cells::previous(s_.input,s_.cursor);
    else if (code == Right) s_.cursor = cells::next(s_.input,s_.cursor);
    else if (code == 8 || code == Delete) {
        const int first = code == 8 ? cells::previous(s_.input,s_.cursor) : s_.cursor;
        const int last = code == 8 ? s_.cursor : cells::next(s_.input,s_.cursor);
        s_.input.remove(first,last-first);
        s_.cursor = first;
        s_.commandIndex = 0;
        s_.dismissSuggestions = false;
    } else if (!text.isEmpty()) insertText(text);
}

} // namespace tui
