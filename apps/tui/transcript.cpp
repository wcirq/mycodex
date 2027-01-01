#include "transcript.hpp"
#include "cells.hpp"

namespace tui {
namespace {
struct Output {
    int columns;
    QVector<Line> rows;

    void gap() {
        if (!rows.isEmpty() && !rows.last().text.isEmpty()) rows.append(Line{});
    }

    void add(const QString &text, Tone tone = Tone::Normal, QString prefix = {}) {
        int width = cells::width(prefix);
        if (width + 2 > columns) {
            prefix.clear();
            width = 0;
        }
        const auto source = cells::clean(text);
        const auto parts = cells::wrap(source, qMax(1, columns - width));
        qsizetype offset = 0;
        for (const auto &part : parts) {
            const bool wrapped = offset > 0 && source.at(offset-1) != '\n';
            rows.append(Line{prefix + part, tone, -1, wrapped, prefix == "│ " ? int(prefix.size()) : 0});
            offset += part.size();
            if (offset < source.size() && source.at(offset) == '\n') ++offset;
        }
    }

    void markdown(const QString &content) {
        QString fence;
        for (const auto &line : cells::clean(content).split('\n')) {
            const auto trimmed = line.trimmed();
            if (!fence.isEmpty()) {
                if (trimmed == fence) fence.clear();
                else add(line, Tone::Code, "│ ");
                continue;
            }
            if (trimmed.startsWith("```") || trimmed.startsWith("~~~")) {
                int n = 3;
                while (n < trimmed.size() && trimmed.at(n) == trimmed.front()) ++n;
                fence = trimmed.left(n);
                const QString language = trimmed.mid(n).trimmed();
                if (!language.isEmpty()) add(language, Tone::Muted, "│ ");
                continue;
            }
            int heading = 0;
            while (heading < 6 && heading < line.size() && line[heading] == '#') ++heading;
            if (heading && heading < line.size() && line[heading] == ' ') add(line.mid(heading + 1), Tone::Title);
            else if (line.startsWith("- ") || line.startsWith("* ")) add("• " + line.mid(2));
            else if (line.startsWith("> ")) add(line.mid(2), Tone::Muted, "│ ");
            else if (trimmed.isEmpty()) gap();
            else add(line);
        }
    }
};

bool toolFailed(const QString &result) {
    return result.startsWith("错误：")
        || (result.startsWith("退出码: ") && !result.startsWith("退出码: 0 (正常)"));
}

void previewFile(Output &out, const QJsonObject &p) {
    const QString before = p.value("oldContent").toString(), after = p.value("newContent").toString();
    if (before == after) {
        out.add(p.value("isNewFile").toBool() ? "创建空文件" : "内容无变化", Tone::Muted);
        return;
    }
    if (after.isEmpty()) out.add("写入后文件将为空", Tone::Warning);
    const auto oldLines = before.isEmpty() ? QStringList{} : before.split('\n');
    const auto newLines = after.isEmpty() ? QStringList{} : after.split('\n');
    qsizetype head = 0, left = oldLines.size(), right = newLines.size();
    while (head < left && head < right && oldLines[head] == newLines[head]) ++head;
    while (left > head && right > head && oldLines[left - 1] == newLines[right - 1]) {
        --left;
        --right;
    }
    out.add(QString("变更预览 · 从第 %1 行开始").arg(head + 1), Tone::Title);
    for (auto i = head; i < left; ++i) out.add(oldLines[i], Tone::Error, "- ");
    for (auto i = head; i < right; ++i) out.add(newLines[i], Tone::Success, "+ ");
}
} // namespace

QVector<Line> chatLines(const QJsonArray &messages, const QString &live, int columns, bool expanded,
                        const QSet<int> &toggled) {
    Output out{columns, {}};
    QVector<int> steps;
    int tools = 0, failures = 0;
    auto flushSteps = [&] {
        if (steps.isEmpty()) return;
        const int group = steps.first();
        const bool open = expanded != toggled.contains(group);
        QString summary = open ? "▾ " : "▸ ";
        summary += tools ? QString("工具 × %1").arg(tools) : QString("处理过程");
        if (failures) summary += QString(" · %1 次失败").arg(failures);
        const QString click = open ? " · 点击收起" : " · 点击展开";
        const QString all = expanded ? " · Ctrl+R 收起全部" : " · Ctrl+R 展开全部";
        if (cells::width(summary + click) <= columns) summary += click;
        if (cells::width(summary + all) <= columns) summary += all;
        if (cells::width(summary) > columns) summary = cells::fit(summary, columns, true);
        out.rows.append(Line{summary, failures ? Tone::Warning : Tone::Muted, group});
        if (open) {
            for (int index : steps) {
                const auto step = messages.at(index).toObject();
                const auto text = step.value("content").toString();
                if (step.value("role").toString() == "tool") {
                    out.add(step.value("meta").toObject().value("name").toString("工具"),
                            toolFailed(text) ? Tone::Error : Tone::Accent, "│ ");
                }
                if (!text.isEmpty()) out.add(text, Tone::Muted, "│ ");
            }
        }
        steps.clear();
        tools = failures = 0;
    };
    for (int index = 0; index < messages.size(); ++index) {
        const auto message = messages.at(index).toObject();
        const auto meta = message.value("meta").toObject();
        if (meta.value("workflow_internal").toBool()) continue;
        const QString role = message.value("role").toString(), text = message.value("content").toString();
        if (role == "tool") {
            ++tools;
            if (toolFailed(text)) ++failures;
            steps.append(index);
        } else if (role == "assistant" && !meta.value("tool_calls").toArray().isEmpty()) {
            if (!text.isEmpty()) steps.append(index);
        } else if (role == "user") {
            flushSteps();
            out.gap();
            out.add((meta.value("steer").toBool() ? "› 补充  " : "› ") + text, Tone::User);
            for (const auto &file : meta.value("attachments").toArray()) {
                out.add("附件  " + file.toObject().value("name").toString(), Tone::Muted);
            }
        } else if (role == "assistant" && !text.isEmpty()) {
            flushSteps();
            out.gap();
            out.add(meta.value("agent_name").toString("助手"), Tone::Accent);
            out.markdown(text);
        } else if (role == "notice") {
            flushSteps();
            out.add("! " + text, meta.contains("session_id") || text == "已取消" ? Tone::Warning : Tone::Error);
        }
    }
    flushSteps();
    if (!live.isEmpty()) {
        out.gap();
        out.add("助手 · 正在生成", Tone::Accent);
        out.markdown(live);
    }
    if (!out.rows.isEmpty() && out.rows.last().text.isEmpty()) out.rows.removeLast();
    return out.rows;
}

QVector<Line> approvalLines(const QJsonObject &p, int columns) {
    Output out{columns, {}};
    const QString name = p.value("name").toString(), target = p.value("target").toString();
    if (name.isEmpty()) return {};
    const auto field = [&](const QString &label, const QString &value, Tone tone = Tone::Muted) {
        if (!value.isEmpty()) out.add(label + "  " + value, tone);
    };
    if (name == "ask_user") {
        out.add("等待回答", Tone::Accent);
        field("提问者", p.value("agentName").toString());
        out.add(target, Tone::Title);
        for (const auto &option : p.value("options").toArray()) out.add("• " + option.toString());
        return out.rows;
    }

    const bool external = name == "external_source";
    const bool write = name == "write_file" || name == "apply_patch";
    const int total = p.value("confirmationTotal").toInt();
    QString action = name;
    if (external) action = "外部调用";
    else if (write) action = p.value("isNewFile").toBool() ? "创建文件" : "修改文件";
    else if (name == "run_command") action = "运行命令";
    else if (name == "start_background_job") action = "启动后台任务";
    else if (name == "file_conflict") action = "文件写入冲突";
    else if (name == "command_conflict") action = "项目占用冲突";
    if (total > 0) action += QString(" · 第 %1/%2 次确认").arg(p.value("confirmationStep").toInt()).arg(total);
    out.add("待确认 · " + action, total > 0 ? Tone::Error : Tone::Warning);
    field(external ? "接口" : "任务", p.value("title").toString());
    field("智能体", p.value("agentName").toString());
    field("原因", p.value("riskReason").toString(), Tone::Warning);
    const QString directory = p.value("workspaceRoot").toString();
    field("工作目录", directory);
    if (target != directory || external || write || name == "file_conflict")
        field("目标", p.value("absoluteTarget").toString(target), Tone::Title);
    field("占用会话", p.value("conflictingSessionId").toString());
    field("占用任务", p.value("conflictingTurnId").toString());
    if (!p.value("command").toString().isEmpty()) {
        QString label = external ? "请求参数" : "完整命令";
        const auto shell = p.value("shell").toString();
        if (!shell.isEmpty()) label += " · " + shell;
        const int ms = p.value("timeoutMs").toInt();
        if (!external && name != "command_conflict" && ms > 0)
            label += QString(" · 超时 %1 秒").arg(ms / 1000.0);
        out.add(label, Tone::Title);
        out.add(p.value("command").toString(), Tone::Code, "│ ");
    }
    if (write) previewFile(out, p);
    field("授权范围", p.value("approvalScopeHint").toString());
    if (total == 0 && !external) {
        if (p.value("requiresExplicitApproval").toBool() && (name == "run_command" || name == "start_background_job"))
            out.add("2 / 3 同时放行普通命令和同名程序的不同参数。", Tone::Muted);
        out.add("4 开启本会话免审批，关键文件破坏性操作仍需三次确认。", Tone::Warning);
    }
    return out.rows;
}

QString approvalKeys(const QJsonObject &p) {
    const auto name = p.value("name").toString();
    if (name.isEmpty()) return {};
    if (name == "ask_user") return "输入回答 · Enter 提交";
    if (p.value("confirmationTotal").toInt() > 0)
        return QString("0 拒绝  1 确认 %1/%2").arg(p.value("confirmationStep").toInt()).arg(p.value("confirmationTotal").toInt());
    if (name == "external_source") return "0 拒绝  1 批准一次";
    if (name == "file_conflict" || name == "command_conflict") return "0 拒绝  1 继续  4 会话免审批";
    if (p.value("requiresExplicitApproval").toBool()) {
        if (name == "run_command" || name == "start_background_job")
            return "0 拒绝  1 一次  2 本轮同名  3 会话同名  4 会话免审批";
        return "0 拒绝  1 批准一次  4 会话免审批";
    }
    return "0 拒绝  1 一次  2 本轮  3 本会话  4 会话免审批";
}
} // namespace tui
