#include <workbench/history_window.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace wb {
namespace {

struct Group {
    int first = 0;
    int after = 0;
    qint64 characters = 0;
    bool complete = true;
};

qint64 messageCharacters(const Message &message) {
    qint64 count = message.content.size();
    if (message.role == QLatin1String("assistant") && message.meta.value("tool_calls").isArray())
        count += QString::fromUtf8(QJsonDocument(message.meta.value("tool_calls").toArray()).toJson(QJsonDocument::Compact)).size();
    return count;
}

QString clipped(const QString &text, int limit) {
    if (limit <= 0) return {};
    if (text.size() <= limit) return text;
    if (limit < 24) return text.right(limit);
    const int head = limit / 2 - 8;
    return text.left(head) + QStringLiteral("\n[…省略…]\n") + text.right(limit - head - 8);
}

QVector<Group> makeGroups(const QVector<Message> &history) {
    QVector<Group> groups;
    for (int i = 0; i < history.size();) {
        Group group;
        group.first = i;
        const Message &message = history.at(i++);
        group.characters += messageCharacters(message);
        const QJsonArray calls = message.meta.value("tool_calls").toArray();
        if (message.role == QLatin1String("assistant") && !calls.isEmpty()) {
            QSet<QString> expected;
            for (const QJsonValue &value : calls) {
                const QString id = value.toObject().value("id").toString();
                if (id.isEmpty() || expected.contains(id)) group.complete = false;
                expected.insert(id);
            }
            QSet<QString> seen;
            while (i < history.size() && history.at(i).role == QLatin1String("tool")) {
                const Message &result = history.at(i++);
                group.characters += messageCharacters(result);
                const QString id = result.meta.value("tool_call_id").toString();
                if (!expected.contains(id) || seen.contains(id)) group.complete = false;
                seen.insert(id);
            }
            if (seen != expected) group.complete = false;
        } else if (message.role == QLatin1String("tool")) {
            group.complete = false;
        }
        group.after = i;
        groups.push_back(group);
    }
    return groups;
}

QString outcome(const Message &message) {
    const QString status = message.meta.value("status").toString().toLower();
    if (status == QLatin1String("failed") || status == QLatin1String("error")) return QStringLiteral("失败");
    if (status == QLatin1String("completed") || status == QLatin1String("success")) return QStringLiteral("完成");
    const QString prefix = message.content.left(64).trimmed().toLower();
    if (prefix.startsWith(QLatin1String("exit code: 0")) || prefix.startsWith(QStringLiteral("退出码: 0"))) return QStringLiteral("完成");
    if (prefix.startsWith(QLatin1String("exit code:")) || prefix.startsWith(QStringLiteral("退出码:"))) return QStringLiteral("失败");
    return QStringLiteral("已返回");
}

QString omittedSummary(const QVector<Message> &history, int omitted) {
    QMap<QString, int> toolCounts;
    QMap<QString, int> outcomes;
    int calls = 0;
    int results = 0;
    for (int i = 0; i < omitted; ++i) {
        const Message &message = history.at(i);
        if (message.role == QLatin1String("assistant")) {
            for (const QJsonValue &value : message.meta.value("tool_calls").toArray()) {
                QString name = value.toObject().value("function").toObject().value("name").toString();
                if (name.isEmpty()) name = QStringLiteral("未知工具");
                ++toolCounts[clipped(name, 32)];
                ++calls;
            }
        } else if (message.role == QLatin1String("tool")) {
            ++outcomes[outcome(message)];
            ++results;
        }
    }
    QStringList tools;
    for (auto it = toolCounts.cbegin(); it != toolCounts.cend() && tools.size() < 8; ++it)
        tools << QStringLiteral("%1×%2").arg(it.key()).arg(it.value());
    QStringList resultTypes;
    for (auto it = outcomes.cbegin(); it != outcomes.cend(); ++it)
        resultTypes << QStringLiteral("%1%2").arg(it.key()).arg(it.value());
    QString summary = QStringLiteral("[较早上下文已省略：%1 条消息，%2 次工具调用，%3 条工具返回。")
                          .arg(omitted).arg(calls).arg(results);
    if (!tools.isEmpty()) summary += QStringLiteral(" 工具：") + tools.join(QStringLiteral("、")) + QStringLiteral("。");
    if (!resultTypes.isEmpty()) summary += QStringLiteral(" 返回状态：") + resultTypes.join(QStringLiteral("、")) + QStringLiteral("。");
    summary += QStringLiteral(" 省略的工具结果不代表项目当前状态；需要时重新读取文件并核对。]");
    return summary;
}

} // namespace

HistoryWindowResult buildHistoryWindow(const QVector<Message> &fullHistory,
                                       const QString &currentTurnPrompt, int maxCharacters) {
    HistoryWindowResult result;
    const qint64 budget = std::max(0, maxCharacters);
    const QVector<Group> groups = makeGroups(fullHistory);
    bool valid = true;
    for (const Group &group : groups) {
        result.originalCharacters += group.characters;
        valid = valid && group.complete;
    }
    if (valid && result.originalCharacters <= budget) {
        result.messages = fullHistory;
        result.sentCharacters = result.originalCharacters;
        return result;
    }
    if (budget == 0) {
        result.omittedMessages = fullHistory.size();
        return result;
    }

    const qint64 reserve = std::min<qint64>(10000, std::max<qint64>(128, budget / 6));
    const qint64 suffixBudget = std::max<qint64>(0, budget - reserve);
    int firstGroup = groups.size();
    qint64 suffixCharacters = 0;
    for (int i = groups.size() - 1; i >= 0; --i) {
        const Group &group = groups.at(i);
        if (!group.complete || suffixCharacters + group.characters > suffixBudget) break;
        suffixCharacters += group.characters;
        firstGroup = i;
    }
    const int firstMessage = firstGroup < groups.size() ? groups.at(firstGroup).first : fullHistory.size();
    result.omittedMessages = firstMessage;

    bool promptInSuffix = currentTurnPrompt.isEmpty();
    for (int i = firstMessage; i < fullHistory.size() && !promptInSuffix; ++i)
        promptInSuffix = fullHistory.at(i).role == QLatin1String("user")
                         && fullHistory.at(i).content == currentTurnPrompt;

    const int prefixBudget = int(std::min<qint64>(20000, budget - suffixCharacters));
    QStringList omittedUserMessages;
    for (int i = firstMessage - 1; i >= 0 && omittedUserMessages.size() < 3; --i) {
        const Message &message = fullHistory.at(i);
        if (message.role == QLatin1String("user") && message.content != currentTurnPrompt)
            omittedUserMessages.prepend(message.content);
    }
    QString promptBlock;
    if (!promptInSuffix && !currentTurnPrompt.isEmpty()) {
        if (prefixBudget <= 16) promptBlock = clipped(currentTurnPrompt, prefixBudget);
        else {
            const QString label = QStringLiteral("\n[当前任务] ");
            const int promptLimit = std::max(1, std::min(16000, prefixBudget * 3 / 5 - int(label.size())));
            promptBlock = label + clipped(currentTurnPrompt, promptLimit);
        }
    }
    const int extraBudget = std::max(0, prefixBudget - int(promptBlock.size()));
    QString extra;
    if (result.omittedMessages > 0) {
        const int summaryLimit = std::min(1500, std::max(0, extraBudget / 2));
        extra = clipped(omittedSummary(fullHistory, result.omittedMessages), summaryLimit);
    }
    if (!omittedUserMessages.isEmpty()) {
        const int steerBudget = std::min(4000, std::max(0, extraBudget - int(extra.size())));
        const int perMessage = std::max(0, steerBudget / int(omittedUserMessages.size()) - 12);
        if (perMessage > 0) {
            for (const QString &text : omittedUserMessages)
                extra += QStringLiteral("\n[近期用户补充] ") + clipped(text, perMessage);
        }
    }
    if (extra.size() > extraBudget) extra = extra.left(extraBudget);
    const QString note = extra + promptBlock;
    if (!note.isEmpty()) {
        Message context;
        context.role = QStringLiteral("user");
        context.content = note;
        result.messages.push_back(context);
        result.sentCharacters += messageCharacters(context);
    }
    for (int i = firstMessage; i < fullHistory.size(); ++i) {
        result.messages.push_back(fullHistory.at(i));
        result.sentCharacters += messageCharacters(fullHistory.at(i));
    }
    return result;
}

} // namespace wb
