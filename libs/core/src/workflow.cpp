#include <workbench/workflow.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <cmath>

namespace wb {
namespace {

bool fail(QString *error, const QString &message) {
    if (error) *error = message;
    return false;
}

bool validCoordinate(const QJsonValue &value) {
    return value.isDouble() && std::isfinite(value.toDouble()) && std::abs(value.toDouble()) <= 20000;
}

} // namespace

QJsonObject defaultWorkflow() {
    const QJsonArray nodes{
        QJsonObject{{"id", "start"}, {"type", "start"}, {"name", QStringLiteral("开始")},
                    {"providerId", ""}, {"prompt", ""}, {"tools", false}, {"x", 40}, {"y", 120}},
        QJsonObject{{"id", "agent-1"}, {"type", "agent"}, {"name", QStringLiteral("编程助手")},
                    {"providerId", ""}, {"prompt", ""}, {"tools", true}, {"x", 310}, {"y", 120}},
        QJsonObject{{"id", "end"}, {"type", "end"}, {"name", QStringLiteral("完成")},
                    {"providerId", ""}, {"prompt", ""}, {"tools", false}, {"x", 580}, {"y", 120}}
    };
    const QJsonArray edges{QJsonObject{{"from", "start"}, {"to", "agent-1"}},
                           QJsonObject{{"from", "agent-1"}, {"to", "end"}}};
    return QJsonObject{{"revision", 0}, {"nodes", nodes}, {"edges", edges}};
}

QVector<QJsonObject> orderedAgentNodes(const QJsonObject &definition) {
    const QJsonArray nodes = definition.value("nodes").toArray();
    const QJsonArray edges = definition.value("edges").toArray();
    QHash<QString, QJsonObject> byId;
    QString startId;
    for (const QJsonValue &value : nodes) {
        const QJsonObject node = value.toObject();
        const QString id = node.value("id").toString();
        if (id.isEmpty() || byId.contains(id)) return {};
        byId.insert(id, node);
        if (node.value("type").toString() == "start") startId = id;
    }
    if (startId.isEmpty()) return {};
    QHash<QString, QString> next;
    for (const QJsonValue &value : edges) {
        const QJsonObject edge = value.toObject();
        const QString from = edge.value("from").toString();
        const QString to = edge.value("to").toString();
        if (from.isEmpty() || to.isEmpty() || next.contains(from)) return {};
        next.insert(from, to);
    }
    QVector<QJsonObject> agents;
    QSet<QString> visited;
    QString current = startId;
    while (!current.isEmpty() && !visited.contains(current)) {
        visited.insert(current);
        const auto node = byId.value(current);
        if (node.isEmpty()) return {};
        const QString type = node.value("type").toString();
        if (type == "agent") agents.push_back(node);
        if (type == "end") return visited.size() == nodes.size() ? agents : QVector<QJsonObject>{};
        current = next.value(current);
    }
    return {};
}

bool validateWorkflow(const QJsonObject &definition, const QVector<Provider> &providers, QString *error) {
    const QJsonArray nodes = definition.value("nodes").toArray();
    const QJsonArray edges = definition.value("edges").toArray();
    if (nodes.size() < 3 || nodes.size() > 10 || edges.size() != nodes.size() - 1)
        return fail(error, QStringLiteral("工作流须包含开始、1 到 8 个智能体和结束节点"));
    if (QJsonDocument(definition).toJson(QJsonDocument::Compact).size() > 120000)
        return fail(error, QStringLiteral("工作流配置过大"));
    const QRegularExpression idPattern("^[A-Za-z0-9_-]{1,64}$");
    QHash<QString, QString> types;
    QHash<QString, int> incoming;
    QHash<QString, int> outgoing;
    int startCount = 0, endCount = 0, agentCount = 0;
    for (const QJsonValue &value : nodes) {
        if (!value.isObject()) return fail(error, QStringLiteral("节点格式无效"));
        const QJsonObject node = value.toObject();
        const QString id = node.value("id").toString();
        const QString type = node.value("type").toString();
        const QString name = node.value("name").toString().trimmed();
        if (!idPattern.match(id).hasMatch() || types.contains(id))
            return fail(error, QStringLiteral("节点 ID 无效或重复"));
        if (name.isEmpty() || name.size() > 80)
            return fail(error, QStringLiteral("节点名称须为 1 到 80 字"));
        if (!validCoordinate(node.value("x")) || !validCoordinate(node.value("y")))
            return fail(error, QStringLiteral("节点坐标无效"));
        types.insert(id, type);
        if (type == "start") ++startCount;
        else if (type == "end") ++endCount;
        else if (type == "agent") {
            ++agentCount;
            if (!node.value("prompt").isString() || !node.value("providerId").isString())
                return fail(error, QStringLiteral("智能体提示词和模型连接须为文本"));
            const QString prompt = node.value("prompt").toString();
            const QString providerId = node.value("providerId").toString();
            if (prompt.size() > 12000) return fail(error, QStringLiteral("智能体提示词超过 12000 字"));
            if (!node.value("tools").isBool()) return fail(error, QStringLiteral("智能体工具权限须为布尔值"));
            if (!providerId.isEmpty()) {
                bool known = false;
                for (const auto &provider : providers)
                    if (provider.id == providerId && !provider.model.trimmed().isEmpty()) { known = true; break; }
                if (!known) return fail(error, QStringLiteral("智能体引用的模型连接不可用：") + providerId);
            }
        } else return fail(error, QStringLiteral("不支持的节点类型：") + type);
    }
    if (startCount != 1 || endCount != 1 || agentCount < 1 || agentCount > 8)
        return fail(error, QStringLiteral("工作流须有且仅有一个开始、一个结束和 1 到 8 个智能体"));
    QSet<QString> uniqueEdges;
    for (const QJsonValue &value : edges) {
        if (!value.isObject()) return fail(error, QStringLiteral("连线格式无效"));
        const QJsonObject edge = value.toObject();
        const QString from = edge.value("from").toString();
        const QString to = edge.value("to").toString();
        if (!types.contains(from) || !types.contains(to) || from == to)
            return fail(error, QStringLiteral("连线引用无效节点"));
        const QString edgeKey = from + QChar(0) + to;
        if (uniqueEdges.contains(edgeKey)) return fail(error, QStringLiteral("连线重复"));
        uniqueEdges.insert(edgeKey);
        ++outgoing[from]; ++incoming[to];
    }
    for (auto it = types.cbegin(); it != types.cend(); ++it) {
        const QString type = it.value();
        if (incoming.value(it.key()) != (type == "start" ? 0 : 1)
            || outgoing.value(it.key()) != (type == "end" ? 0 : 1))
            return fail(error, QStringLiteral("当前版本仅支持单条从开始到结束的智能体路线"));
    }
    if (orderedAgentNodes(definition).size() != agentCount)
        return fail(error, QStringLiteral("工作流包含环路或不可到达节点"));
    return true;
}

} // namespace wb
