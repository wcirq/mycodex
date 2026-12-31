#include <workbench/gateway.hpp>
#include <workbench/history_window.hpp>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <cstdio>
#include <cstdlib>

namespace {

void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

wb::Message message(const QString &role, const QString &content, const QJsonObject &meta = {}) {
    wb::Message result;
    result.role = role;
    result.content = content;
    result.meta = meta;
    return result;
}

wb::Message assistantCall(const QString &id, const QString &name, const QString &arguments) {
    const QJsonArray calls{QJsonObject{{"id", id}, {"type", "function"},
        {"function", QJsonObject{{"name", name}, {"arguments", arguments}}}}};
    return message(QStringLiteral("assistant"), {}, {{"tool_calls", calls}});
}

wb::Message toolResult(const QString &id, const QString &name, const QString &content) {
    return message(QStringLiteral("tool"), content, {{"tool_call_id", id}, {"name", name}});
}

void checkCanonicalPairs(const QVector<wb::Message> &history) {
    QSet<QString> pending;
    for (const auto &item : history) {
        if (item.role == QLatin1String("assistant")) {
            check(pending.isEmpty(), "assistant before tool results were complete");
            for (const auto &value : item.meta.value("tool_calls").toArray()) {
                const QString id = value.toObject().value("id").toString();
                check(!id.isEmpty() && !pending.contains(id), "invalid tool call id");
                pending.insert(id);
            }
        } else if (item.role == QLatin1String("tool")) {
            const QString id = item.meta.value("tool_call_id").toString();
            check(pending.remove(id), "orphan tool result");
        } else {
            check(pending.isEmpty(), "user message before tool results were complete");
        }
    }
    check(pending.isEmpty(), "unfinished tool call at end of history");
}

void checkGateway(const QVector<wb::Message> &history, const QString &kind) {
    wb::Provider provider{{}, kind, kind, QStringLiteral("https://example.test/v1"), QStringLiteral("test-model"), {}};
    const auto request = wb::Gateway::build(provider, QStringLiteral("system"), history, {}, false);
    const QByteArray json = QJsonDocument(request.body).toJson(QJsonDocument::Compact);
    QJsonParseError error;
    check(QJsonDocument::fromJson(json, &error).isObject() && error.error == QJsonParseError::NoError,
          "gateway request must be valid JSON");
    const QJsonArray native = request.body.value("messages").toArray();
    QSet<QString> pending;
    int pendingOllama = 0;
    for (const auto &value : native) {
        const QJsonObject item = value.toObject();
        const QString role = item.value("role").toString();
        if (kind == QLatin1String("anthropic")) {
            const QJsonArray blocks = item.value("content").toArray();
            for (const auto &blockValue : blocks) {
                const QJsonObject block = blockValue.toObject();
                if (block.value("type") == QLatin1String("tool_use"))
                    pending.insert(block.value("id").toString());
                if (block.value("type") == QLatin1String("tool_result"))
                    check(pending.remove(block.value("tool_use_id").toString()), "Anthropic orphan tool result");
            }
        } else if (role == QLatin1String("assistant")) {
            check(kind == QLatin1String("ollama") ? pendingOllama == 0 : pending.isEmpty(),
                  "gateway assistant before tool results");
            for (const auto &callValue : item.value("tool_calls").toArray()) {
                if (kind == QLatin1String("ollama")) ++pendingOllama;
                else pending.insert(callValue.toObject().value("id").toString());
            }
        } else if (role == QLatin1String("tool")) {
            if (kind == QLatin1String("ollama")) check(pendingOllama-- > 0, "Ollama orphan tool result");
            else check(pending.remove(item.value("tool_call_id").toString()), "OpenAI orphan tool result");
        } else if (role == QLatin1String("user")) {
            check(kind == QLatin1String("ollama") ? pendingOllama == 0 : pending.isEmpty(),
                  "gateway user before tool results");
        }
    }
    check(pending.isEmpty() && pendingOllama == 0, "gateway unfinished tool calls");
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QVector<wb::Message> shortHistory{
        message(QStringLiteral("user"), QStringLiteral("Check a.cpp")),
        assistantCall(QStringLiteral("read-1"), QStringLiteral("read_file"), QStringLiteral("{\"path\":\"a.cpp\"}")),
        toolResult(QStringLiteral("read-1"), QStringLiteral("read_file"), QStringLiteral("contents")),
        message(QStringLiteral("assistant"), QStringLiteral("Done"))};
    const auto normal = wb::buildHistoryWindow(shortHistory, QStringLiteral("Check a.cpp"), 3000);
    check(normal.omittedMessages == 0 && normal.messages.size() == shortHistory.size(), "short history unchanged");
    for (int i = 0; i < shortHistory.size(); ++i)
        check(normal.messages.at(i).role == shortHistory.at(i).role
                  && normal.messages.at(i).content == shortHistory.at(i).content
                  && normal.messages.at(i).meta == shortHistory.at(i).meta, "short message changed");

    QVector<wb::Message> large;
    large.push_back(message(QStringLiteral("user"), QStringLiteral("Implement the project feature")));
    for (int i = 0; i < 40; ++i) {
        const QString id = QStringLiteral("read-%1").arg(i);
        large.push_back(assistantCall(id, QStringLiteral("read_file"), QStringLiteral("{\"path\":\"file.cpp\"}")));
        large.push_back(toolResult(id, QStringLiteral("read_file"), QString(2500, QLatin1Char('x'))));
    }
    large.push_back(message(QStringLiteral("user"), QStringLiteral("Also keep the command-line frontend working")));
    const QJsonArray recentCalls{
        QJsonObject{{"id", "recent-1"}, {"function", QJsonObject{{"name", "search_code"}, {"arguments", "{\"query\":\"main\"}"}}}},
        QJsonObject{{"id", "recent-2"}, {"function", QJsonObject{{"name", "read_file"}, {"arguments", "{\"path\":\"main.cpp\"}"}}}}};
    large.push_back(message(QStringLiteral("assistant"), {}, {{"tool_calls", recentCalls}}));
    large.push_back(toolResult(QStringLiteral("recent-1"), QStringLiteral("search_code"), QStringLiteral("main.cpp:12")));
    large.push_back(toolResult(QStringLiteral("recent-2"), QStringLiteral("read_file"), QStringLiteral("int main() {}")));
    large.push_back(message(QStringLiteral("user"), QStringLiteral("Continue and verify the build")));
    const auto window = wb::buildHistoryWindow(large, QStringLiteral("Continue and verify the build"), 3500);
    check(window.omittedMessages > 0 && window.sentCharacters <= 3500, "long history bounded");
    check(window.originalCharacters > window.sentCharacters, "older context omitted");
    check(window.messages.first().role == QLatin1String("user")
              && window.messages.first().content.contains(QStringLiteral("工具")), "omission note includes tools");
    check(window.messages.last().content == QStringLiteral("Continue and verify the build"), "current prompt retained");
    int preservedRecentResults = 0;
    for (const auto &item : window.messages)
        if (item.role == QLatin1String("tool") && item.meta.value("tool_call_id").toString().startsWith(QStringLiteral("recent-")))
            ++preservedRecentResults;
    check(preservedRecentResults == 2, "latest multi-call tool exchange retained whole");
    checkCanonicalPairs(window.messages);
    for (const QString &kind : {QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("ollama")})
        checkGateway(window.messages, kind);

    QVector<wb::Message> huge{
        message(QStringLiteral("user"), QStringLiteral("Original task")),
        assistantCall(QStringLiteral("huge"), QStringLiteral("write_file"),
                      QStringLiteral("{\"content\":\"") + QString(10000, QLatin1Char('x')) + QStringLiteral("\"}")),
        toolResult(QStringLiteral("huge"), QStringLiteral("write_file"), QString(10000, QLatin1Char('y'))),
        message(QStringLiteral("user"), QStringLiteral("Latest task"))};
    const auto hugeWindow = wb::buildHistoryWindow(huge, QStringLiteral("Latest task"), 600);
    check(hugeWindow.sentCharacters <= 600 && hugeWindow.omittedMessages > 0, "huge tool exchange omitted whole");
    checkCanonicalPairs(hugeWindow.messages);
    for (const QString &kind : {QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("ollama")})
        checkGateway(hugeWindow.messages, kind);
    return 0;
}
