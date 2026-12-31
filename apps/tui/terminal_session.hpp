#pragma once

#include <rpc_client.hpp>

#include <QEventLoop>
#include <QJsonArray>
#include <QTextStream>
#include <QTimer>

#include <atomic>
#include <csignal>
#include <mutex>
#include <queue>
#include <thread>

namespace tui {

inline std::atomic_bool interruptRequested = false;
inline void onInterrupt(int) { interruptRequested.store(true); }

// Terminal input is owned by the TUI. The daemon never reads stdin.
class InputPump final {
public:
    InputPump() {
        std::thread([this]() {
            QTextStream input(stdin);
            for (;;) {
                const QString line = input.readLine();
                if (line.isNull()) { eof_.store(true); return; }
                std::lock_guard<std::mutex> lock(mutex_);
                lines_.push(line);
            }
        }).detach();
    }
    bool take(QString &line) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (lines_.empty()) return false;
        line = lines_.front(); lines_.pop();
        return true;
    }
    bool eof() const { return eof_.load(); }
    QString readLine() {
        QString line;
        if (take(line) || eof()) return line;
        QEventLoop loop;
        QTimer poll;
        poll.setInterval(20);
        QObject::connect(&poll, &QTimer::timeout, &loop, [&]() { if (take(line) || eof()) loop.quit(); });
        poll.start(); loop.exec();
        return line;
    }
private:
    std::mutex mutex_;
    std::queue<QString> lines_;
    std::atomic_bool eof_ = false;
};
inline InputPump &stdinPump() {
    static auto *pump = new InputPump; // A blocked console read can outlive the Qt loop.
    return *pump;
}

inline qint64 lastMessageId(RpcClient &client, const QString &sessionId) {
    const QJsonArray messages = client.call("messages", {{"sessionId", sessionId}}).value("result").toArray();
    return messages.isEmpty() ? 0 : messages.last().toObject().value("id").toInteger();
}

// Start and display one backend turn. Existing turns can be started through
// either `start` or `runSchedule`; all interaction then uses events and RPC.
inline int runTurn(RpcClient &client, QString sessionId, const QString &method,
                   const QJsonObject &params, InputPump *input, QTextStream &out,
                   bool *exitChat = nullptr) {
    QEventLoop loop;
    QString turnId;
    QString reason;
    QString pendingName;
    bool pendingRequiresExplicitApproval = false;
    QString streamedAssistant;
    bool streamedTool = false;
    bool finished = false;
    bool success = false;
    bool refreshQueued = false;
    qint64 lastId = sessionId.isEmpty() ? 0 : lastMessageId(client, sessionId);

    const auto refreshMessages = [&]() {
        if (sessionId.isEmpty()) return;
        const QJsonObject reply = client.call("messages", {{"sessionId", sessionId}});
        if (!reply.value("ok").toBool()) return;
        for (const QJsonValue &value : reply.value("result").toArray()) {
            const QJsonObject message = value.toObject();
            const qint64 id = message.value("id").toInteger();
            if (id <= lastId) continue;
            lastId = id;
            const QString role = message.value("role").toString();
            const QString content = message.value("content").toString();
            if (role == "assistant" && !content.isEmpty()
                && !message.value("meta").toObject().value("workflow_internal").toBool()) {
                if (streamedAssistant.isEmpty() || content != streamedAssistant) out << "\n助手> " << content;
                out << "\n"; streamedAssistant.clear();
            } else if (role == "tool") {
                if (!streamedTool)
                    out << "\n工具> " << message.value("meta").toObject().value("name").toString()
                        << "\n" << content.left(3000) << "\n";
                else { out << "\n"; streamedTool = false; }
            }
        }
        out.flush();
    };
    const auto queueMessageRefresh = [&]() {
        if (refreshQueued) return;
        refreshQueued = true;
        QTimer::singleShot(0, &loop, [&]() { refreshQueued = false; refreshMessages(); });
    };
    const auto eventConnection = QObject::connect(&client, &RpcClient::eventReceived, &loop,
        [&](const QString &name, const QJsonObject &data) {
            const QString eventSession = data.value("sessionId").toString();
            if (name == "turnStarted" && sessionId.isEmpty()) {
                sessionId = eventSession;
                turnId = data.value("turnId").toString();
            }
            if (name == "changed") { queueMessageRefresh(); return; }
            if (!eventSession.isEmpty() && eventSession != sessionId) return;
            if (name == "turnStarted" && !data.value("routeName").toString().isEmpty()) {
                out << "\n工作流 · " << data.value("routeName").toString()
                    << " · " << data.value("routeReason").toString() << "\n";
                out.flush();
            } else if (name == "assistantDelta") {
                const QString text = data.value("text").toString();
                if (text.isEmpty()) return;
                if (streamedAssistant.isEmpty()) out << "\n助手> ";
                streamedAssistant += text; out << text; out.flush();
            } else if (name == "toolDelta") {
                const QString text = data.value("text").toString();
                if (text.isEmpty()) return;
                if (!streamedTool) out << "\n工具输出> ";
                streamedTool = true; out << text; out.flush();
            } else if (name == "approval") {
                pendingName = data.value("name").toString();
                pendingRequiresExplicitApproval = data.value("requiresExplicitApproval").toBool();
                if (pendingName == "ask_user") {
                    out << "\n[需要你的回答] " << data.value("target").toString() << "\n";
                    for (const QJsonValue &option : data.value("options").toArray())
                        out << "  - " << option.toString() << "\n";
                    out << "回答> ";
                } else if (pendingName == "external_source") {
                    out << "\n[需要批准外部调用] " << data.value("title").toString()
                        << "\n请求目标：" << data.value("target").toString()
                        << "\n执行智能体：" << data.value("agentName").toString()
                        << "\n原因：" << data.value("riskReason").toString()
                        << "\n请求参数：\n" << data.value("command").toString().trimmed()
                        << "\n仅授权本次调用。输入 yes 批准一次，输入 no 拒绝：";
                } else if (pendingName == "model_budget") {
                    out << "\n[模型调用检查点] 本轮已调用 " << data.value("modelCallsUsed").toInt()
                        << " / " << data.value("modelCallBudget").toInt()
                        << " 次，任务已暂停，未标记失败。\n"
                        << "输入 yes 再运行 20 次，或输入 1–200 的追加次数；输入 stop 结束本轮：";
                } else if (pendingName == "file_conflict" || pendingName == "command_conflict") {
                    out << (pendingName == "file_conflict" ? "\n[文件写入冲突] " : "\n[命令执行冲突] ")
                        << "当前任务请求 " << data.value("target").toString()
                        << "\n另一任务会话: " << data.value("conflictingSessionId").toString()
                        << "\n另一轮次: " << data.value("conflictingTurnId").toString()
                        << "\n输入 yes 等待写入范围释放后继续；其他输入取消本次操作。"
                        << "此确认不会跳过之后的具体操作审批：";
                } else {
                    out << "\n[需要批准] " << pendingName << " · " << data.value("target").toString() << "\n";
                    if (!data.value("agentName").toString().isEmpty())
                        out << "执行智能体: " << data.value("agentName").toString() << "\n";
                    if (!data.value("riskReason").toString().isEmpty())
                        out << "需要确认的原因: " << data.value("riskReason").toString() << "\n";
                    if (pendingName == "start_background_job")
                        out << "后台任务: " << data.value("title").toString()
                            << "\n最长运行: " << data.value("timeoutMs").toInt() / 1000
                            << " 秒；关闭进度查看窗口不会取消任务。\n";
                    const QString oldText = data.value("oldContent").toString();
                    const QString newText = data.value("newContent").toString();
                    if (!oldText.isEmpty() || !newText.isEmpty())
                        out << "--- 原内容 ---\n" << oldText << "\n+++ 新内容 +++\n" << newText << "\n";
                    else out << "工作目录: " << data.value("target").toString()
                             << "\n解释器: " << data.value("shell").toString()
                             << "\n命令: " << data.value("command").toString() << "\n";
                    if (!data.value("approvalScopeHint").toString().isEmpty())
                        out << "授权范围: " << data.value("approvalScopeHint").toString() << "\n";
                    const bool critical = data.value("confirmationTotal").toInt() > 0;
                    if (critical)
                        out << "关键文件破坏性操作，第 " << data.value("confirmationStep").toInt()
                            << "/" << data.value("confirmationTotal").toInt()
                            << " 次确认。只能输入 yes 或其他内容拒绝：";
                    else {
                    const bool commandScope = pendingName == "run_command" || pendingName == "start_background_job";
                    out << (pendingRequiresExplicitApproval && commandScope
                        ? "输入 yes 仅批准一次、all 在本次回答批准同程序、session 在本会话批准同程序、unrestricted 本会话一般操作免审批；其他输入拒绝："
                        : pendingRequiresExplicitApproval
                            ? "输入 yes 只批准此操作、unrestricted 本会话一般操作免审批；其他输入拒绝："
                            : "输入 yes 批准一次、all 批准本次回答、session 为此会话自动批准普通操作、unrestricted 本会话一般操作免审批；其他输入拒绝：");
                    }
                }
                out.flush();
            } else if (name == "turnCompleted") {
                const QString completedTurn = data.value("turnId").toString();
                if (!turnId.isEmpty() && completedTurn != turnId) return;
                turnId = completedTurn;
                reason = data.value("reason").toString();
                success = data.value("status").toString() == "completed";
                finished = true;
                loop.quit();
            }
        });

    const QJsonObject started = client.call(method, params);
    if (!started.value("ok").toBool()) {
        out << "错误: " << started.value("error").toString() << "\n"; out.flush();
        QObject::disconnect(eventConnection);
        return 1;
    }
    if (method == "start") turnId = started.value("result").toObject().value("turnId").toString();
    else if (method == "runSchedule") sessionId = started.value("result").toString();
    if (sessionId.isEmpty()) {
        out << "错误: 后端没有返回运行会话\n"; out.flush();
        QObject::disconnect(eventConnection);
        return 1;
    }
    if (method == "runSchedule") out << "运行会话: " << sessionId << "\n";
    out << (input ? "运行中可输入补充指示；/stop 中断；Ctrl+C 中断。\n" : "运行中…\n");
    out.flush();

    QTimer inputTimer;
    inputTimer.setInterval(20);
    QObject::connect(&inputTimer, &QTimer::timeout, &loop, [&]() {
        if (interruptRequested.exchange(false)) {
            out << "\n正在中断任务…\n"; out.flush();
            client.call("interrupt", {{"turnId", turnId}});
            return;
        }
        if (!input) return;
        QString line;
        while (input->take(line)) {
            const QString trimmed = line.trimmed();
            if (trimmed == "/stop" || trimmed == "/cancel" || trimmed == "/exit") {
                if (trimmed == "/exit" && exitChat) *exitChat = true;
                client.call("interrupt", {{"turnId", turnId}});
                return;
            }
            if (trimmed == "/help") {
                out << "\n运行中输入文字可追加指示；等待确认时用 /steer <内容> 补充。审批时 yes 批准一次、all 批准本次回答同程序、session 为本会话同程序授权、unrestricted 为本会话一般操作免审批；外部工具审批仅支持 yes 或 no，关键文件破坏性操作仍须三次确认。/approval on|off|all 可切换会话授权；/stop 中断；/exit 退出会话。\n";
                out.flush(); continue;
            }
            if (trimmed.startsWith("/approval ")) {
                const QString mode = trimmed.mid(10).trimmed().toLower();
                if (mode != "on" && mode != "off" && mode != "all") {
                    out << "请输入 /approval on、off 或 all。\n";
                    out.flush(); continue;
                }
                const QJsonObject reply = mode == "all"
                    ? client.call("setSessionFullAutoApprove", {{"sessionId", sessionId}, {"enabled", true}})
                    : client.call("setSessionAutoApprove", {{"sessionId", sessionId}, {"enabled", mode == "on"}});
                out << (reply.value("ok").toBool()
                    ? (mode == "all" ? "本会话一般操作免审批已开启；关键文件破坏性操作仍须三次确认。\n"
                       : mode == "on" ? "本会话自动批准普通操作已开启。\n" : "本会话自动批准已关闭。\n")
                    : QStringLiteral("设置失败：") + reply.value("error").toString() + '\n');
                out.flush(); continue;
            }
            if (trimmed.startsWith("/steer ")) {
                const QJsonObject reply = client.call("steer", {{"sessionId", sessionId}, {"turnId", turnId},
                                                              {"text", trimmed.mid(7)}});
                if (!reply.value("ok").toBool()) out << "追加指示失败: " << reply.value("error").toString() << "\n";
                else out << "补充指示已排队，将在下一次模型调用中使用。\n";
                out.flush(); continue;
            }
            if (!pendingName.isEmpty()) {
                QJsonObject reply;
                if (pendingName == "ask_user")
                    reply = client.call("answerQuestion", {{"answer", line}, {"turnId", turnId}});
                else if (pendingName == "external_source") {
                    const bool accepted = trimmed.compare("yes", Qt::CaseInsensitive) == 0;
                    if (!accepted && trimmed.compare("no", Qt::CaseInsensitive) != 0) {
                        out << "此项只能单次授权。输入 yes 批准一次，输入 no 拒绝：";
                        out.flush(); continue;
                    }
                    reply = client.call("approve", {{"accepted", accepted}, {"turnId", turnId}});
                }
                else if (pendingName == "model_budget") {
                    if (trimmed.compare("stop", Qt::CaseInsensitive) == 0) {
                        reply = client.call("interrupt", {{"turnId", turnId}});
                    } else {
                        bool validNumber = false;
                        const int amount = trimmed.compare("yes", Qt::CaseInsensitive) == 0
                            ? 20 : trimmed.toInt(&validNumber);
                        if (trimmed.compare("yes", Qt::CaseInsensitive) != 0
                            && (!validNumber || amount < 1 || amount > 200)) {
                            out << "请输入 yes、1–200 的追加次数，或 stop。\n";
                            out.flush(); continue;
                        }
                        reply = client.call("continueModelCalls", {{"turnId", turnId}, {"additional", amount}});
                    }
                }
                else if ((pendingName == "file_conflict" || pendingName == "command_conflict"
                          || (pendingRequiresExplicitApproval
                              && pendingName != "run_command" && pendingName != "start_background_job"))
                         && (trimmed.compare("all", Qt::CaseInsensitive) == 0
                             || trimmed.compare("session", Qt::CaseInsensitive) == 0)) {
                    out << "此操作需要单独确认；请输入 yes 批准一次，或输入其他内容拒绝。\n";
                    out.flush(); continue;
                } else if (trimmed.compare("all", Qt::CaseInsensitive) == 0)
                    reply = client.call("approveTurn", {{"turnId", turnId}});
                else if (trimmed.compare("session", Qt::CaseInsensitive) == 0)
                    reply = client.call("approveSession", {{"turnId", turnId}});
                else if (trimmed.compare("unrestricted", Qt::CaseInsensitive) == 0)
                    reply = client.call("approveSessionAll", {{"turnId", turnId}});
                else reply = client.call("approve", {{"accepted", trimmed.compare("yes", Qt::CaseInsensitive) == 0},
                                                     {"turnId", turnId}});
                if (!reply.value("ok").toBool()) out << "处理确认失败: " << reply.value("error").toString() << "\n";
                else {
                    const QJsonObject state = client.call("active", {{"sessionId", sessionId}}).value("result").toObject();
                    const QJsonObject current = state.value("pending").toObject();
                    pendingName = current.value("name").toString();
                    pendingRequiresExplicitApproval = current.value("requiresExplicitApproval").toBool();
                    if (current.value("confirmationTotal").toInt() > 0)
                        out << "仍待第 " << current.value("confirmationStep").toInt() << "/"
                            << current.value("confirmationTotal").toInt()
                            << " 次确认：请输入 yes 继续，其他输入取消。\n";
                }
                out.flush(); continue;
            }
            QString guidance = line;
            if (trimmed.startsWith("/steer ")) guidance = trimmed.mid(7);
            if (!guidance.trimmed().isEmpty()) {
                const QJsonObject reply = client.call("steer", {{"sessionId", sessionId}, {"turnId", turnId},
                                                                 {"text", guidance}});
                if (!reply.value("ok").toBool()) out << "追加指示失败: " << reply.value("error").toString() << "\n";
                out.flush();
            }
        }
        if (input->eof() && !pendingName.isEmpty()) {
            out << "\n输入已结束，取消待确认任务。\n"; out.flush();
            client.call("interrupt", {{"turnId", turnId}});
        }
    });
    const auto previousHandler = std::signal(SIGINT, onInterrupt);
    if (!finished) {
        inputTimer.start();
        loop.exec();
        inputTimer.stop();
    }
    if (previousHandler != SIG_ERR) std::signal(SIGINT, previousHandler);
    QObject::disconnect(eventConnection);
    refreshMessages();
    const QJsonObject usage = client.call("usage", {{"sessionId", sessionId}}).value("result").toObject();
    out << "\n状态: " << reason << " · 会话用量: 输入 " << usage.value("input").toInteger()
        << " / 输出 " << usage.value("output").toInteger()
        << (usage.value("complete").toBool() ? " token" : " token（部分请求用量未知）") << "\n";
    out.flush();
    return success ? 0 : 1;
}

} // namespace tui
