#include "fullscreen.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QSocketNotifier>
#include <QTextStream>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace tui {
namespace {
// Long parameter values and tool lists must remain accessible by scrolling.
QStringList wrapLines(const QString &text, int width) {
    QStringList lines;
    QString line;
    int used = 0;
    for (const QChar ch : text) {
        if (ch == '\n') {
            lines << line;
            line.clear();
            used = 0;
            continue;
        }
        const int span = ch.isHighSurrogate() ? 4 : ch.isLowSurrogate() ? 0 : ch.unicode() >= 0x1100 ? 2 : 1;
        if (used + span > width) {
            lines << line;
            line.clear();
            used = 0;
        }
        line += ch.category() == QChar::Other_Control ? QChar(' ') : ch;
        used += span;
    }
    if (!line.isEmpty()) lines << line;
    return lines;
}

QString joinedStrings(const QJsonArray &array) {
    QStringList items;
    for (const auto &item : array) items << item.toString();
    return items.join(QStringLiteral("、"));
}
} // namespace

Fullscreen::Fullscreen(RpcClient &client) : client_(client) {
    connect(&client_, &RpcClient::eventReceived, this, [this](const QString &name, const QJsonObject &data) {
        const QString eventSession = data.value("sessionId").toString();
        if (name == "changed") { QTimer::singleShot(0, this, [this]() { refreshNavigation(); }); return; }
        if (!eventSession.isEmpty() && eventSession != sessionId_) return;
        if (name == "turnStarted") {
            turnId_ = data.value("turnId").toString(); active_ = true; live_.clear();
            status_ = "正在运行工作流";
        } else if (name == "workflowRoute") {
            status_ = QString("工作流 · %1 · %2").arg(data.value("routeName").toString(), data.value("reason").toString());
        } else if (name == "assistantDelta") {
            live_ += data.value("text").toString();
            if (live_.size() > 16000) live_ = live_.right(16000);
        } else if (name == "toolDelta") {
            const QString text = data.value("text").toString();
            status_ = QStringLiteral("工具输出：") + text.simplified().left(140);
        } else if (name == "approval") {
            pending_ = data;
            scroll_ = 0;
            status_ = data.value("riskReason").toString(data.value("target").toString());
        } else if (name == "turnCompleted") {
            active_ = false; pending_ = {}; live_.clear(); calls_ = 0;
            status_ = QStringLiteral("本轮结束：") + data.value("reason").toString();
            QTimer::singleShot(0, this, [this]() { refreshMessages(); });
        } else if (name == "status") status_ = data.value("text").toString(status_);
        dirty_ = true;
    });
}

Fullscreen::~Fullscreen() {
    if (screenEntered_) write("\x1b[?25h\x1b[?1049l");
#ifdef Q_OS_WIN
    if (inputHandle_) SetConsoleMode(static_cast<HANDLE>(inputHandle_), originalInputMode_);
    if (outputHandle_) SetConsoleMode(static_cast<HANDLE>(outputHandle_), originalOutputMode_);
#else
    if (originalTermios_) {
        tcsetattr(STDIN_FILENO, TCSANOW, originalTermios_);
        delete originalTermios_;
    }
    fcntl(STDIN_FILENO, F_SETFL, originalFlags_);
#endif
}

int Fullscreen::run() {
#ifdef Q_OS_WIN
    inputHandle_ = GetStdHandle(STD_INPUT_HANDLE);
    outputHandle_ = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(static_cast<HANDLE>(inputHandle_), &originalInputMode_)
        || !GetConsoleMode(static_cast<HANDLE>(outputHandle_), &originalOutputMode_)) {
        QTextStream(stderr) << "全屏 TUI 需要真实终端。请打开 Open-CLI.cmd 后运行。\n";
        inputHandle_ = outputHandle_ = nullptr;
        return 1;
    }
    SetConsoleMode(static_cast<HANDLE>(inputHandle_),
                   (originalInputMode_ & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT)) | ENABLE_WINDOW_INPUT);
    SetConsoleMode(static_cast<HANDLE>(outputHandle_), originalOutputMode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    connect(&poll_, &QTimer::timeout, this, [this]() {
        DWORD count = 0;
        if (!GetNumberOfConsoleInputEvents(static_cast<HANDLE>(inputHandle_), &count)) return;
        while (count-- > 0) {
            INPUT_RECORD record{}; DWORD read = 0;
            if (!ReadConsoleInputW(static_cast<HANDLE>(inputHandle_), &record, 1, &read) || !read) break;
            if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) dirty_ = true;
            if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) continue;
            const auto &event = record.Event.KeyEvent;
            const bool control = (event.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
            if (control && event.wVirtualKeyCode == 'C') key(3);
            else if (control && event.wVirtualKeyCode == 'N') key(14);
            else if (control && event.wVirtualKeyCode == 'L') key(12);
            else if (event.wVirtualKeyCode == VK_UP) key(1001);
            else if (event.wVirtualKeyCode == VK_DOWN) key(1002);
            else if (event.wVirtualKeyCode == VK_RETURN) key(13);
            else if (event.wVirtualKeyCode == VK_BACK) key(8);
            else if (event.wVirtualKeyCode == VK_TAB) key(9);
            else if (event.wVirtualKeyCode == VK_ESCAPE) key(27);
            else if (event.uChar.UnicodeChar >= 32) key(0, QChar(event.uChar.UnicodeChar));
        }
    });
    poll_.start(30);
#else
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        QTextStream(stderr) << "全屏 TUI 需要真实终端。\n";
        return 1;
    }
    originalTermios_ = new termios;
    tcgetattr(STDIN_FILENO, originalTermios_);
    termios raw = *originalTermios_;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    originalFlags_ = fcntl(STDIN_FILENO, F_GETFL);
    fcntl(STDIN_FILENO, F_SETFL, originalFlags_ | O_NONBLOCK);
    notifier_ = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
    connect(notifier_, &QSocketNotifier::activated, this, [this]() {
        char bytes[128]; ssize_t size = 0;
        while ((size = ::read(STDIN_FILENO, bytes, sizeof(bytes))) > 0)
            for (ssize_t i = 0; i < size; ++i) consumeByte(bytes[i]);
    });
#endif
    write("\x1b[?1049h\x1b[?25l");
    screenEntered_ = true;
    refreshNavigation();
    refreshActive();
    connect(&poll_, &QTimer::timeout, this, [this]() { if (dirty_) draw(); });
    if (!poll_.isActive()) poll_.start(50);
    connect(&activeRefresh_, &QTimer::timeout, this, [this]() {
        if (active_ && !sessionId_.isEmpty()) refreshActive();
    });
    activeRefresh_.start(1800);
    draw();
    loop_.exec();
    return 0;
}

void Fullscreen::write(const QString &value) {
#ifdef Q_OS_WIN
    if (outputHandle_) {
        DWORD written = 0;
        WriteConsoleW(static_cast<HANDLE>(outputHandle_),
                      reinterpret_cast<const wchar_t *>(value.utf16()), DWORD(value.size()), &written, nullptr);
        return;
    }
#endif
    const QByteArray bytes = value.toUtf8();
    fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    fflush(stdout);
}

int Fullscreen::terminalWidth() const {
#ifdef Q_OS_WIN
    CONSOLE_SCREEN_BUFFER_INFO info{};
    return outputHandle_ && GetConsoleScreenBufferInfo(static_cast<HANDLE>(outputHandle_), &info)
        ? info.srWindow.Right - info.srWindow.Left + 1 : 100;
#else
    winsize size{};
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col ? size.ws_col : 100;
#endif
}
int Fullscreen::terminalHeight() const {
#ifdef Q_OS_WIN
    CONSOLE_SCREEN_BUFFER_INFO info{};
    return outputHandle_ && GetConsoleScreenBufferInfo(static_cast<HANDLE>(outputHandle_), &info)
        ? info.srWindow.Bottom - info.srWindow.Top + 1 : 30;
#else
    winsize size{};
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row ? size.ws_row : 30;
#endif
}
QString Fullscreen::fit(const QString &value, int width) const {
    QString result;
    int used = 0;
    for (const QChar ch : value) {
        if (ch == '\n' || ch == '\r' || ch == QChar::Null) break;
        const int span = ch.unicode() >= 0x1100 ? 2 : 1;
        if (used + span > width) break;
        result += ch.category() == QChar::Other_Control ? QChar(' ') : ch;
        used += span;
    }
    return result + QString(qMax(0, width - used), ' ');
}

void Fullscreen::refreshNavigation() {
    const QString previous = sessionId_;
    entries_.clear();
    projects_ = client_.call("projects").value("result").toArray();
    for (const auto &projectValue : projects_) {
        const QJsonObject project = projectValue.toObject();
        const QString id = project.value("id").toString();
        entries_.push_back({project.value("name").toString(), id, {}, true});
        for (const auto &sessionValue : client_.call("sessions", {{"projectId", id}}).value("result").toArray()) {
            const QJsonObject session = sessionValue.toObject();
            entries_.push_back({session.value("title").toString(), id, session.value("id").toString(), false});
        }
    }
    if (!previous.isEmpty()) {
        for (int i = 0; i < entries_.size(); ++i)
            if (entries_[i].sessionId == previous) { selection_ = i; dirty_ = true; return; }
    }
    if (!entries_.isEmpty()) select(qBound(0, selection_, entries_.size() - 1));
    else { sessionId_.clear(); projectId_.clear(); conversation_.clear(); dirty_ = true; }
}
void Fullscreen::select(int index) {
    if (index < 0 || index >= entries_.size()) return;
    selection_ = index;
    projectId_ = entries_[index].projectId;
    sessionId_ = entries_[index].sessionId;
    conversation_.clear(); live_.clear(); scroll_ = 0;
    if (!sessionId_.isEmpty()) refreshMessages();
    refreshActive();
    dirty_ = true;
}
void Fullscreen::refreshMessages() {
    conversation_.clear();
    if (sessionId_.isEmpty()) return;
    const QJsonArray messages = client_.call("messages", {{"sessionId", sessionId_}}).value("result").toArray();
    for (const auto &value : messages) {
        const QJsonObject message = value.toObject();
        const QString role = message.value("role").toString();
        if (message.value("meta").toObject().value("workflow_internal").toBool()) continue;
        if (role == "user" || role == "assistant") {
            const QString prefix = role == "user" ? QStringLiteral("你：") : QStringLiteral("助手：");
            for (const auto &line : message.value("content").toString().split('\n'))
                conversation_ << prefix + line;
        } else if (role == "tool") {
            conversation_ << QStringLiteral("工具 · ") + message.value("meta").toObject().value("name").toString()
                + QStringLiteral("：") + message.value("content").toString().simplified().left(160);
        }
    }
    dirty_ = true;
}
void Fullscreen::refreshActive() {
    if (sessionId_.isEmpty()) { active_ = false; pending_ = {}; return; }
    const QJsonObject state = client_.call("active", {{"sessionId", sessionId_}}).value("result").toObject();
    active_ = state.value("busy").toBool();
    turnId_ = state.value("turnId").toString();
    pending_ = state.value("pending").toObject();
    calls_ = state.value("modelCallsUsed").toInt();
    dirty_ = true;
}

void Fullscreen::showWorkflow(const QString &mode) {
    const int width = qMax(60, terminalWidth());
    auto append = [&](const QString &text) {
        for (const auto &line : wrapLines(text, width - qMin(28, width / 3) - 3)) conversation_ << line;
    };
    scroll_ = 0;
    if (mode == "trace") {
        if (sessionId_.isEmpty()) { status_ = "请先选择一个会话"; return; }
        const auto turns = client_.call("turns", {{"sessionId",sessionId_}});
        if (!turns.value("ok").toBool()) { status_ = turns.value("error").toString(); return; }
        const auto list = turns.value("result").toArray();
        if (list.isEmpty()) { status_ = "该会话还没有运行记录"; return; }
        const auto turn = list.last().toObject();
        const auto id = turn.value("id").toString();
        append("工作流 · 最近一轮 · " + turn.value("prompt").toString().simplified().left(100));
        qint64 cursor = 0;
        constexpr int pageSize = 200;
        while (true) {
            const auto response = client_.call("events", {{"sessionId",sessionId_}, {"turnId",id},
                                                {"afterId",cursor}, {"limit",pageSize}});
            if (!response.value("ok").toBool()) { status_ = response.value("error").toString(); return; }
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
                    const auto label = data.value("label").toString();
                    const auto reason = data.value("reason").toString();
                    append(QString("  %1 → %2  %3").arg(label.isEmpty() ? data.value("port").toString() : label,
                                               data.value("to").toString(), reason));
                } else if (type == "item.started" && data.value("type") == "tool") {
                    append("  工具 · " + data.value("sourceName").toString(data.value("name").toString()));
                }
            }
            if (events.size() < pageSize) break;
            const auto next = events.last().toObject().value("id").toInteger();
            if (next <= cursor) break;
            cursor = next;
        }
        append("本轮状态 · " + turn.value("status").toString());
        status_ = "以上为已记录的步骤 · ↑↓ 滚动";
        return;
    }
    QJsonObject params;
    if (!projectId_.isEmpty()) params.insert("projectId", projectId_);
    const bool toolsOnly = !mode.isEmpty();
    if (toolsOnly) params.insert("trigger","chat");
    const auto reply = client_.call(toolsOnly ? "previewWorkflow" : projectId_.isEmpty() ? "getGlobalWorkflow" : "getWorkflow", params);
    if (!reply.value("ok").toBool()) { status_ = reply.value("error").toString(); return; }
    const auto flow = reply.value("result").toObject();
    append(QString("工作流 · 版本 %1 · 规则版本 %2").arg(flow.value("revision").toInt()).arg(flow.value("ruleRevision").toInt()));
    if (toolsOnly) {
        append("能力检查 · 仅列出各智能体可用工具，发送任务后由模型判断分支");
        for (const auto &entry : flow.value("agents").toArray()) {
            const auto agent = entry.toObject();
            const auto tools = joinedStrings(agent.value("capabilityIds").toArray());
            append(QString("  %1 · %2").arg(agent.value("name").toString(), tools.isEmpty() ? QString("无可用工具") : tools));
        }
        status_ = "未发送示例，未调用模型或工具 · ↑↓ 滚动";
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
    status_ = "/flow tools 检查能力 · /flow trace 查看最近一轮 · ↑↓ 滚动";
}

void Fullscreen::submit() {
    const QString value = input_.trimmed(); input_.clear();
    if (value.isEmpty()) { dirty_ = true; return; }
    if (value == "/quit" || value == "/exit") { loop_.quit(); return; }
    if (value == "/help") {
        status_ = QStringLiteral("/flow [tools|trace] · /capabilities · /project 路径 · /models · /model ID · /stop · /approval on|off|all · /quit");
    } else if (value.startsWith("/project ")) {
        const auto reply = client_.call("addProject", {{"path", value.mid(9).trimmed()}});
        status_ = reply.value("ok").toBool() ? QStringLiteral("项目已加入") : reply.value("error").toString();
        refreshNavigation();
    } else if (value == "/new") key(14);
    else if (value == "/models") {
        const QJsonArray models = client_.call("providers").value("result").toArray();
        conversation_ << QStringLiteral("可用模型连接：");
        for (const auto &entry : models) {
            const QJsonObject model = entry.toObject();
            conversation_ << QStringLiteral("  ") + model.value("name").toString() + QStringLiteral(" · ")
                + model.value("model").toString() + QStringLiteral(" · ") + model.value("id").toString();
        }
        status_ = models.isEmpty() ? QStringLiteral("尚无模型连接；可用命令式 CLI 或桌面设置新增")
                                   : QStringLiteral("输入 /model <连接 ID> 切换");
    }
    else if (value == "/capabilities") {
        const auto reply = client_.call("getCapabilityConfig");
        if (!reply.value("ok").toBool()) status_ = reply.value("error").toString();
        else {
            const QJsonObject config = reply.value("result").toObject();
            conversation_ << QStringLiteral("已配置能力（版本 %1）：").arg(config.value("revision").toInt());
            for (const QJsonValue &entry : config.value("sources").toArray()) {
                const QJsonObject source = entry.toObject();
                conversation_ << QStringLiteral("  %1 · %2 · %3")
                                     .arg(source.value("enabled").toBool() ? QStringLiteral("启用") : QStringLiteral("停用"),
                                          source.value("name").toString(), source.value("kind").toString());
            }
            status_ = QStringLiteral("用桌面端或 CLI capabilities show/save 配置");
        }
    } else if (value == "/flow" || value.startsWith("/flow ")) {
        showWorkflow(value.mid(5).trimmed());
    } else if (value.startsWith("/model ")) {
        providerId_ = value.mid(7).trimmed(); status_ = QStringLiteral("当前模型连接：") + providerId_;
    } else if (value == "/stop") {
        const auto reply = client_.call("interrupt", {{"turnId", turnId_}});
        status_ = reply.value("ok").toBool() ? QStringLiteral("正在停止") : reply.value("error").toString();
    } else if (value.startsWith("/approval ")) {
        const QString mode = value.mid(10).trimmed().toLower();
        if (mode != "on" && mode != "off" && mode != "all") status_ = QStringLiteral("请输入 /approval on、off 或 all");
        else {
            const auto reply = mode == "all"
                ? client_.call("setSessionFullAutoApprove", {{"sessionId", sessionId_}, {"enabled", true}})
                : client_.call("setSessionAutoApprove", {{"sessionId", sessionId_}, {"enabled", mode == "on"}});
            status_ = reply.value("ok").toBool()
                ? (mode == "all" ? QStringLiteral("本会话一般操作免审批；关键文件破坏性操作仍需三次确认") : QStringLiteral("会话审批已更新"))
                : reply.value("error").toString();
        }
    } else if (!pending_.value("name").toString().isEmpty()
               && pending_.value("name").toString() == "ask_user") {
        const auto reply = client_.call("answerQuestion", {{"turnId", turnId_}, {"answer", value}});
        status_ = reply.value("ok").toBool() ? QStringLiteral("已提交回答") : reply.value("error").toString();
        if (reply.value("ok").toBool()) pending_ = {};
    } else if (sessionId_.isEmpty()) status_ = QStringLiteral("先选择项目并按 Ctrl+N 创建会话");
    else if (active_) {
        const auto reply = client_.call("steer", {{"sessionId", sessionId_}, {"turnId", turnId_}, {"text", value}});
        status_ = reply.value("ok").toBool() ? QStringLiteral("补充指示已加入当前任务") : reply.value("error").toString();
    } else {
        const auto reply = client_.call("start", {{"sessionId", sessionId_}, {"prompt", value}, {"providerId", providerId_}});
        if (reply.value("ok").toBool()) {
            active_ = true; turnId_ = reply.value("result").toObject().value("turnId").toString();
            conversation_ << QStringLiteral("你：") + value; live_.clear(); status_ = QStringLiteral("任务已开始");
        } else status_ = reply.value("error").toString();
    }
    dirty_ = true;
}

void Fullscreen::key(int code, QChar character) {
    if (code == 3) {
        if (active_) { client_.call("interrupt", {{"turnId", turnId_}}); status_ = QStringLiteral("正在停止任务"); }
        else loop_.quit();
    } else if (code == 27) { navFocus_ = false; input_.clear(); }
    else if (code == 9) navFocus_ = !navFocus_;
    else if (code == 14) {
        if (projectId_.isEmpty()) status_ = QStringLiteral("先用 /project 路径 添加项目");
        else {
            const auto reply = client_.call("addSession", {{"projectId", projectId_}, {"title", QStringLiteral("新对话")}, {"providerId", providerId_}});
            if (reply.value("ok").toBool()) {
                const QString id = reply.value("result").toString(); refreshNavigation();
                for (int i = 0; i < entries_.size(); ++i) if (entries_[i].sessionId == id) { select(i); break; }
                navFocus_ = false; status_ = QStringLiteral("新会话已创建");
            } else status_ = reply.value("error").toString();
        }
    } else if (code == 12) { refreshNavigation(); refreshMessages(); status_ = QStringLiteral("已刷新"); }
    else if (navFocus_ && (code == 1001 || code == 1002)) {
        select(qBound(0, selection_ + (code == 1001 ? -1 : 1), entries_.size() - 1));
    } else if (navFocus_ && code == 13) { navFocus_ = false; }
    else if (code == 1001 || code == 1002) {
        scroll_ = qMax(0, scroll_ + (code == 1001 ? 3 : -3));
    } else if (code == 13) submit();
    else if (code == 8) { if (!input_.isEmpty()) input_.chop(1); }
    else if (!character.isNull()) {
        const QString pendingName = pending_.value("name").toString();
        if (!pendingName.isEmpty() && pendingName != "ask_user" && input_.isEmpty()
            && (character == '1' || character == '2' || character == '3' || character == '4' || character == '0')) {
            if (pendingName == "external_source" && character != '1' && character != '0') {
                status_ = QStringLiteral("外部调用仅支持 1 批准一次，或 0 拒绝");
                dirty_ = true; return;
            }
            const bool critical = pending_.value("confirmationTotal").toInt() > 0;
            const bool scope = pendingName == "run_command" || pendingName == "start_background_job"
                || !pending_.value("requiresExplicitApproval").toBool();
            if ((critical && character != '1' && character != '0')
                || (!scope && (character == '2' || character == '3'))) {
                status_ = critical ? QStringLiteral("关键文件破坏性操作须连续确认三次：按 1 确认当前步骤，或按 0 拒绝")
                                   : QStringLiteral("此项须单独确认：按 1 批准一次，或按 0 拒绝；按 4 开启本会话一般操作免审批");
                dirty_ = true; return;
            }
            const QString choice = character == '1' ? "approve" : character == '2' && scope ? "approveTurn"
                : character == '3' && scope ? "approveSession" : character == '4' ? "approveSessionAll" : "approve";
            const bool accepted = character != '0' && (character == '1' || scope || character == '4');
            const QJsonObject args = choice == "approve" ? QJsonObject{{"turnId", turnId_}, {"accepted", accepted}}
                : QJsonObject{{"turnId", turnId_}};
            const auto reply = client_.call(choice, args);
            status_ = reply.value("ok").toBool() ? (accepted ? QStringLiteral("已确认") : QStringLiteral("已拒绝"))
                                                     : reply.value("error").toString();
            if (reply.value("ok").toBool()) refreshActive();
        } else input_ += character;
    }
    dirty_ = true;
}

void Fullscreen::consumeByte(char byte) {
    const unsigned char code = static_cast<unsigned char>(byte);
    if (!escape_.isEmpty() || code == 27) {
        escape_ += byte;
        if (escape_ == "\x1b[A") { key(1001); escape_.clear(); }
        else if (escape_ == "\x1b[B") { key(1002); escape_.clear(); }
        else if (escape_.size() >= 3 || (escape_.size() == 2 && byte != '[')) { key(27); escape_.clear(); }
        return;
    }
    if (code == 3 || code == 14 || code == 12 || code == 9 || code == 13 || code == 10 || code == 127) {
        key(code == 10 ? 13 : code == 127 ? 8 : code); return;
    }
    if (code < 32) return;
    utf8_ += byte;
    const QString decoded = QString::fromUtf8(utf8_);
    if (decoded.contains(QChar::ReplacementCharacter) && utf8_.size() < 4) return;
    for (const auto ch : decoded) key(0, ch);
    utf8_.clear();
}

void Fullscreen::draw() {
    dirty_ = false;
    const int width = qMax(60, terminalWidth());
    const int height = qMax(18, terminalHeight());
    const int sidebar = qMin(28, width / 3);
    const int body = width - sidebar - 3;
    QString output = "\x1b[H\x1b[2J\x1b[?25l";
    output += "\x1b[1;37;44m" + fit(QStringLiteral(" Workbench  ·  项目 / 会话                         模型：")
        + (providerId_.isEmpty() ? QStringLiteral("会话默认") : providerId_), width) + "\x1b[0m\n";
    QStringList bodyLines;
    for (const auto &line : conversation_) bodyLines << line;
    if (!live_.isEmpty()) for (const auto &line : live_.split('\n')) bodyLines << QStringLiteral("助手… ") + line;
    const bool external = pending_.value("name") == "external_source";
    if (!pending_.value("name").toString().isEmpty()) {
        bodyLines << (external ? QStringLiteral("▸ 外部调用 · ") + pending_.value("title").toString()
                               : QStringLiteral("▸ 待确认：") + pending_.value("name").toString());
        if (!pending_.value("agentName").toString().isEmpty())
            bodyLines << QStringLiteral("  执行智能体：") + pending_.value("agentName").toString();
        bodyLines << QStringLiteral("  原因：") + pending_.value("riskReason").toString();
        if (pending_.value("confirmationTotal").toInt() > 0)
            bodyLines << QStringLiteral("  第 %1/%2 次确认：仅按 1 继续，按 0 取消")
                             .arg(pending_.value("confirmationStep").toInt())
                             .arg(pending_.value("confirmationTotal").toInt());
        if (!pending_.value("target").toString().isEmpty())
            bodyLines.append(wrapLines(QStringLiteral("  目标：") + pending_.value("target").toString(), body));
        if (!pending_.value("command").toString().isEmpty()) {
            const auto label = external ? QStringLiteral("  请求参数：\n") : QStringLiteral("  命令：");
            bodyLines.append(wrapLines(label + pending_.value("command").toString(), body));
        }
        if (!pending_.value("approvalScopeHint").toString().isEmpty())
            bodyLines.append(wrapLines(QStringLiteral("  范围：") + pending_.value("approvalScopeHint").toString(), body));
    }
    const int available = height - 5;
    scroll_ = qMin(scroll_, qMax(0, int(bodyLines.size()) - available));
    const int start = qMax(0, bodyLines.size() - available - scroll_);
    for (int row = 0; row < available; ++row) {
        const int navIndex = row;
        QString nav = navIndex < entries_.size()
            ? QString(entries_[navIndex].project ? QStringLiteral("▣ ") : QStringLiteral("  • ")) + entries_[navIndex].title
            : QString();
        QString left = fit(nav, sidebar);
        if (navIndex == selection_) left = QStringLiteral("\x1b[30;47m") + left + QStringLiteral("\x1b[0m");
        const QString right = start + row < bodyLines.size() ? fit(bodyLines[start + row], body) : QString(body, ' ');
        output += left + QStringLiteral("│ ") + right + '\n';
    }
    QString banner = active_ ? QStringLiteral("运行中 · 模型调用 %1 次").arg(calls_)
                             : QStringLiteral("就绪");
    if (!pending_.value("name").toString().isEmpty()) {
        banner = QStringLiteral("待确认：") + pending_.value("riskReason").toString(pending_.value("target").toString());
        if (external) banner = QStringLiteral("外部调用 · ") + pending_.value("target").toString();
        if (pending_.value("name").toString() == "ask_user") banner = QStringLiteral("请回答：") + pending_.value("target").toString();
    }
    output += "\x1b[1;30;46m" + fit(banner, width) + "\x1b[0m\n";
    output += fit(QStringLiteral("> ") + input_, width) + '\n';
    const QString controls = external
        ? QStringLiteral("1=批准本次调用 0=拒绝 · ↑↓ 查看参数 · Ctrl+C 停止")
        : pending_.value("name").toString() == "ask_user"
        ? QStringLiteral("输入回答并回车 · Ctrl+C 停止")
        : pending_.value("name").toString().isEmpty()
            ? QStringLiteral("Enter 发送/补充 · Tab 导航 · Ctrl+N 新会话 · Ctrl+C 停止/退出 · /help")
            : pending_.value("confirmationTotal").toInt() > 0
                ? QStringLiteral("危险操作第 %1/%2 次确认：1=确认此步 0=取消 · Ctrl+C 停止")
                      .arg(pending_.value("confirmationStep").toInt())
                      .arg(pending_.value("confirmationTotal").toInt())
                : QStringLiteral("审批 1=一次 2=本轮同程序 3=本会话同程序 4=本会话免审批 0=拒绝 · Ctrl+C 停止");
    output += "\x1b[90m" + fit(controls, width) + "\x1b[0m\n";
    output += "\x1b[90m" + fit(status_, width) + "\x1b[0m";
    write(output);
}

} // namespace tui
