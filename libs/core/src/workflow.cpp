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

const QStringList &builtinCapabilityIds() {
    static const QStringList names{"list_files", "read_file", "search_code", "apply_patch",
                                   "write_file", "run_command", "start_background_job", "ask_user"};
    return names;
}

bool validateWorkflowRules(const QJsonObject &rules, QString *error) {
    static const QStringList allowed{"start", "route", "ask", "inspect", "model", "tool",
                                     "approval", "execute", "judge", "finish", "retry"};
    for (auto it = rules.begin(); it != rules.end(); ++it)
        if (!allowed.contains(it.key()) || !it.value().isString() || it.value().toString().size() > 1500)
            return fail(error, QStringLiteral("工作流节点规则无效或超过 1500 字"));
    return true;
}

namespace {

QJsonObject node(QString id, QString type, QString name, int x, int y, QString prompt = {}) {
    QJsonObject result{{"id", id}, {"type", type}, {"name", name}, {"x", x}, {"y", y},
                       {"providerId", ""}, {"prompt", prompt}};
    if (type == "agent") {
        result.insert("enabled", true);
        result.insert("tools", true);
    }
    return result;
}

QJsonObject edge(QString from, QString to, QString port = "next", QString label = {}) {
    return {{"from", from}, {"to", to}, {"port", port}, {"label", label}};
}

QJsonObject graph(const QJsonArray &nodes, const QJsonArray &edges) {
    return {{"graphVersion", 2}, {"revision", 0}, {"nodes", nodes}, {"edges", edges}};
}

} // namespace

QJsonObject directWorkflow() {
    return graph({node("start", "start", "开始", 30, 120),
                  node("agent-1", "agent", "编程助手", 320, 120),
                  node("end", "end", "完成", 610, 120)},
                 {edge("start", "agent-1"), edge("agent-1", "end")});
}

QJsonObject teamWorkflow() {
    return graph({node("start", "start", "开始", 30, 90),
                  node("plan", "agent", "规划", 320, 90, "理解目标、约束和项目背景，交付可验证的实施计划。"),
                  node("implement", "agent", "实施", 610, 90, "参考前序计划执行获授权的任务，交付改动和已知限制。"),
                  node("verify", "agent", "验证", 900, 90, "核对原始要求与实际证据，验证产出，说明结果与限制。"),
                  node("end", "end", "完成", 1190, 90)},
                 {edge("start", "plan"), edge("plan", "implement"),
                  edge("implement", "verify"), edge("verify", "end")});
}

QJsonObject loopWorkflow() {
    auto loop = node("review", "loop", "检查是否需要返工", 610, 60,
                     "仅当上一轮产出仍未满足要求，且有具体可行的新改进方案时继续。已完成、无法推进或需用户决定时退出。");
    loop.insert("maxIterations", 3);
    return graph({node("start", "start", "开始", 30, 70),
                  node("draft", "agent", "首次处理", 320, 70, "完成用户任务并说明验证结果和仍需解决的问题。"),
                  loop,
                  node("improve", "agent", "修正并验证", 610, 300, "针对尚未解决的问题改进产出，核对结果。不要机械地重复同一操作。"),
                  node("end", "end", "完成", 920, 70)},
                 {edge("start", "draft"), edge("draft", "review"),
                  edge("review", "improve", "body", "继续改进"), edge("improve", "review"),
                  edge("review", "end", "exit", "结束")});
}

QJsonObject defaultWorkflow() {
    return graph({node("start", "start", "收到任务", 30, 230),
                  node("intent", "condition", "理解任务", 320, 178,
                       "结合会话上下文、用户真正想得到的结果与可用能力选择最合适的分工。区分用户要求执行的事与引用的材料。"),
                  node("developer", "agent", "编程助手", 635, 20,
                       "先定位相关代码和约束，再实施必要改动并验证结果。只需讲解时直接回答。"),
                  node("operator", "agent", "操作助手", 635, 160,
                       "核对目标、路径、权限和影响范围，再使用可用工具。依据实际观察验证操作结果。"),
                  node("researcher", "agent", "资料助手", 635, 300,
                       "公开资料优先使用联网检索，内部资料先查相应的知识库。核实同名歧义并给出实际来源，失败时如实说明。"),
                  node("general", "agent", "通用助手", 635, 440,
                       "简单问题直接回答。结合上下文理解后续要求，缺少必要信息时主动澄清。"),
                  node("end", "end", "完成", 925, 230)},
                 {edge("start", "intent"),
                  edge("intent", "developer", "programming", "开发、理解、修复或验证软件项目"),
                  edge("intent", "operator", "computer", "执行电脑操作，管理文件、程序或后台任务"),
                  edge("intent", "researcher", "knowledge", "需要获取、检索或核实公开或内部资料"),
                  edge("intent", "general", "fallback", "直接回答、澄清不明确的要求或处理其他任务"),
                  edge("developer", "end"), edge("operator", "end"),
                  edge("researcher", "end"), edge("general", "end")});
}

QJsonObject specialistWorkflow(const QJsonObject &capabilities) {
    auto definition = defaultWorkflow();
    auto nodes = definition.value("nodes").toArray();
    const auto builtins = QJsonArray::fromStringList(builtinCapabilityIds());
    QJsonArray coding = builtins, desktop = builtins, knowledge{"ask_user"}, general = builtins;
    for (const auto &value : capabilities.value("sources").toArray()) {
        const auto source = value.toObject();
        if (!source.value("enabled").toBool()) continue;
        const auto key = "source_" + source.value("id").toString();
        const auto kind = source.value("kind").toString();
        const bool query = kind == "web_search" || kind == "skills" || kind == "crawler"
            || kind == "knowledge_http" || kind == "vector_http" || kind == "database_sqlite"
            || ((kind == "api_http" || kind == "mcp_stdio") && source.value("readOnly").toBool());
        if (query) knowledge.append(key);
        if (query || kind == "git" || kind == "download") coding.append(key);
        if (kind == "download" || kind == "skills" || kind == "mcp_stdio" || kind == "api_http")
            desktop.append(key);
        general.append(key);
    }
    const QHash<QString, QJsonArray> selected{{"developer", coding}, {"operator", desktop},
                                              {"researcher", knowledge}, {"general", general}};
    for (int i = 0; i < nodes.size(); ++i) {
        auto item = nodes.at(i).toObject();
        if (item.value("type") != "agent") continue;
        item.insert("capabilityIds", selected.value(item.value("id").toString()));
        nodes.replace(i, item);
    }
    definition.insert("nodes", nodes);
    return definition;
}

QJsonObject defaultExecutionFlow() {
    const QJsonArray nodes{
        QJsonObject{{"id", "start"}, {"title", QStringLiteral("收到任务")}, {"subtitle", QStringLiteral("用户输入或定时触发")}, {"x", 30}, {"y", 260}},
        QJsonObject{{"id", "route"}, {"title", QStringLiteral("理解与分流")}, {"subtitle", QStringLiteral("目标、约束、可用模型")}, {"x", 250}, {"y", 260}},
        QJsonObject{{"id", "ask"}, {"title", QStringLiteral("向用户澄清")}, {"subtitle", QStringLiteral("阻塞性歧义才提问")}, {"x", 470}, {"y", 35}},
        QJsonObject{{"id", "inspect"}, {"title", QStringLiteral("调查环境")}, {"subtitle", QStringLiteral("搜索、读取、探测")}, {"x", 470}, {"y", 260}},
        QJsonObject{{"id", "model"}, {"title", QStringLiteral("模型决策")}, {"subtitle", QStringLiteral("规划下一步或结束")}, {"x", 690}, {"y", 260}},
        QJsonObject{{"id", "tool"}, {"title", QStringLiteral("选择操作")}, {"subtitle", QStringLiteral("读取 / 编辑 / 命令 / 后台")}, {"x", 910}, {"y", 260}},
        QJsonObject{{"id", "approval"}, {"title", QStringLiteral("风险审批")}, {"subtitle", QStringLiteral("路径、删除、移动、冲突")}, {"x", 1130}, {"y", 35}},
        QJsonObject{{"id", "execute"}, {"title", QStringLiteral("执行与观察")}, {"subtitle", QStringLiteral("流式结果、退出码、差异")}, {"x", 1130}, {"y", 260}},
        QJsonObject{{"id", "judge"}, {"title", QStringLiteral("判断是否继续")}, {"subtitle", QStringLiteral("目标完成？新办法？")}, {"x", 1350}, {"y", 260}},
        QJsonObject{{"id", "finish"}, {"title", QStringLiteral("结束并回答")}, {"subtitle", QStringLiteral("完成或如实说明阻碍")}, {"x", 1570}, {"y", 80}},
        QJsonObject{{"id", "retry"}, {"title", QStringLiteral("调整办法")}, {"subtitle", QStringLiteral("依据错误选择新路径")}, {"x", 1570}, {"y", 455}}
    };
    const QJsonArray edges{
        QJsonObject{{"from", "start"}, {"to", "route"}},
        QJsonObject{{"from", "route"}, {"to", "inspect"}},
        QJsonObject{{"from", "route"}, {"to", "model"}, {"label", QStringLiteral("简单问答")}},
        QJsonObject{{"from", "route"}, {"to", "ask"}, {"label", QStringLiteral("需澄清")}},
        QJsonObject{{"from", "ask"}, {"to", "model"}, {"label", QStringLiteral("已回答")}},
        QJsonObject{{"from", "inspect"}, {"to", "model"}},
        QJsonObject{{"from", "model"}, {"to", "tool"}},
        QJsonObject{{"from", "model"}, {"to", "judge"}, {"label", QStringLiteral("直接回答")}},
        QJsonObject{{"from", "tool"}, {"to", "execute"}, {"label", QStringLiteral("无需审批")}},
        QJsonObject{{"from", "tool"}, {"to", "approval"}, {"label", QStringLiteral("需确认")}},
        QJsonObject{{"from", "approval"}, {"to", "judge"}, {"label", QStringLiteral("批准/拒绝")}},
        QJsonObject{{"from", "execute"}, {"to", "judge"}},
        QJsonObject{{"from", "judge"}, {"to", "finish"}, {"label", QStringLiteral("完成/无可行办法")}},
        QJsonObject{{"from", "judge"}, {"to", "retry"}, {"label", QStringLiteral("有新办法")}},
        QJsonObject{{"from", "retry"}, {"to", "inspect"}, {"label", QStringLiteral("重新调查")}}
    };
    return {{"schemaVersion", 1}, {"nodes", nodes}, {"edges", edges}};
}

namespace {
using Links = QHash<QString, QStringList>;

QSet<QString> reachable(const Links &links, const QString &origin, const QSet<QString> &stopAt = {}) {
    QSet<QString> seen;
    QStringList pending{origin};
    while (!pending.isEmpty()) {
        const auto id = pending.takeLast();
        if (seen.contains(id)) continue;
        seen.insert(id);
        if (!stopAt.contains(id)) pending.append(links.value(id));
    }
    return seen;
}

const QRegularExpression &idPattern() {
    static const QRegularExpression pattern("^[A-Za-z0-9_-]{1,64}$");
    return pattern;
}

bool validCapabilities(const QJsonObject &owner) {
    if (!owner.contains("capabilityIds")) return true;
    const auto ids = owner.value("capabilityIds").toArray();
    if (!owner.value("capabilityIds").isArray() || ids.size() > 80) return false;
    static const QRegularExpression pattern("^[A-Za-z0-9_-]{1,80}$");
    QSet<QString> unique;
    for (const auto &value : ids) {
        const QString id = value.toString();
        if (!pattern.match(id).hasMatch() || unique.contains(id)) return false;
        unique.insert(id);
    }
    return true;
}

bool validTrigger(const QString &trigger) {
    return trigger == "any" || trigger == "chat" || trigger == "schedule";
}

// Only the v1 format had a shared path. Inspect it before upgrading, so a
// malformed edge or permission list never falls back to "use all agents".
bool legacyOrder(const QJsonObject &definition, QJsonArray &ordered, QString *error) {
    const auto nodes = definition.value("nodes").toArray();
    const auto edges = definition.value("edges").toArray();
    if (nodes.size() < 3 || nodes.size() > 10 || edges.size() != nodes.size() - 1
        || QJsonDocument(definition).toJson(QJsonDocument::Compact).size() > 512 * 1024)
        return fail(error, "旧版工作流大小或节点数量无效");
    QHash<QString, QJsonObject> byId;
    QHash<QString, QString> next;
    QString start;
    for (const auto &value : nodes) {
        const auto n = value.toObject();
        const QString id = n.value("id").toString();
        if (byId.contains(id) || !idPattern().match(id).hasMatch() || !validCapabilities(n))
            return fail(error, "旧版节点标识或能力列表无效");
        if (n.value("type") == "start") start = id;
        byId.insert(id, n);
    }
    for (const auto &value : edges) {
        const auto e = value.toObject();
        const QString from = e.value("from").toString();
        const QString to = e.value("to").toString();
        if (next.contains(from) || !byId.contains(from) || !byId.contains(to))
            return fail(error, "旧版连线无效");
        next.insert(from, to);
    }
    for (auto current = start; byId.contains(current); current = next.value(current)) {
        const auto item = byId.take(current);
        const auto expected = ordered.isEmpty() ? "start" : byId.isEmpty() ? "end" : "agent";
        if (item.value("type") != expected) return fail(error, "旧版工作流节点顺序无效");
        ordered.append(item);
    }
    if (!byId.isEmpty()) return fail(error, "旧版工作流包含环路或不可达节点");
    return true;
}

bool legacyRoutes(const QJsonObject &definition, const QJsonArray &ordered, QJsonArray &routes, QString *error) {
    QSet<QString> agents, assigned;
    for (const auto &item : ordered)
        if (item.toObject().value("type") == "agent") agents.insert(item.toObject().value("id").toString());

    routes = definition.value("routes").toArray();
    if ((definition.contains("routes") && !definition.value("routes").isArray()) || routes.size() > 64
        || (definition.contains("fallback") && !definition.value("fallback").isObject()))
        return fail(error, "旧版工作流分支格式无效");
    auto fallback = definition.value("fallback").toObject();
    if (!definition.contains("fallback")) fallback.insert("name", "其他请求");
    fallback.insert("id", "fallback");
    fallback.insert("trigger", "any");
    fallback.insert("enabled", true);
    routes.append(fallback);
    QSet<QString> ids;
    for (const auto &value : routes) {
        const auto route = value.toObject();
        const auto name = route.value("name").toString().trimmed();
        const auto id = route.value("id").toString();
        if (name.isEmpty() || name.size() > 80 || ids.contains(id) || !idPattern().match(id).hasMatch()
            || !route.value("enabled").isBool() || !validTrigger(route.value("trigger").toString())
            || !validCapabilities(route) || (route.contains("prompt") && !route.value("prompt").isString())
            || route.value("prompt").toString().size() > 12000)
            return fail(error, "旧版分支标识、名称、指引或权限无效");
        ids.insert(id);
        if (!route.contains("agentIds")) {
            assigned.unite(agents);
            continue;
        }
        if (!route.value("agentIds").isArray()) return fail(error, name + " 的智能体选择须为数组");
        QSet<QString> unique;
        for (const auto &agent : route.value("agentIds").toArray()) {
            const auto key = agent.toString();
            if (!agents.contains(key) || unique.contains(key))
                return fail(error, name + " 引用了不存在或重复的智能体");
            unique.insert(key);
        }
        assigned.unite(unique);
    }
    // Preserve unassigned roles without silently activating any of them.
    if (assigned != agents) {
        QString id = "unassigned";
        while (ids.contains(id)) id += "_";
        QJsonArray unused;
        for (const auto &value : ordered) {
            const auto key = value.toObject().value("id").toString();
            if (agents.contains(key) && !assigned.contains(key)) unused.append(key);
        }
        routes.append(QJsonObject{{"id", id}, {"name", "旧版未分配智能体"}, {"enabled", false},
                                  {"trigger", "any"}, {"agentIds", unused}});
    }
    return true;
}

QJsonObject withRoutePermissions(QJsonObject agent, const QJsonObject &route) {
    if (route.contains("capabilityIds")) {
        QJsonArray allowed;
        const auto original = agent.value("capabilityIds").toArray();
        for (const auto &tool : route.value("capabilityIds").toArray())
            if (!agent.contains("capabilityIds") || original.contains(tool)) allowed.append(tool);
        agent.insert("capabilityIds", allowed);
    }
    const auto instruction = route.value("prompt").toString().trimmed();
    if (!instruction.isEmpty()) {
        const auto prompt = agent.value("prompt").toString();
        agent.insert("prompt", prompt.isEmpty() ? instruction : instruction + "\n\n" + prompt);
    }
    return agent;
}

} // namespace

QJsonObject upgradeWorkflow(const QJsonObject &definition, QString *error) {
    if (definition.contains("graphVersion")) return definition;
    QJsonArray ordered, routes;
    if (!legacyOrder(definition, ordered, error) || !legacyRoutes(definition, ordered, routes, error)) return {};

    auto upgraded = definition;
    upgraded.insert("graphVersion", 2);
    upgraded.remove("routes");
    upgraded.remove("fallback");
    auto start = ordered.first().toObject();
    auto end = ordered.last().toObject();
    const auto first = start.value("id").toString();
    const auto last = end.value("id").toString();
    const bool branched = routes.size() > 1;
    const int mid = 20 + (int(routes.size()) - 1) * 70;
    if (branched) {
        start.insert("x", 30); start.insert("y", mid);
        end.insert("x", 635 + (int(ordered.size()) - 2) * 290);
        end.insert("y", mid);
    }
    QJsonArray nodes{start}, edges;
    QSet<QString> reserved, used;
    for (const auto &value : ordered) reserved.insert(value.toObject().value("id").toString());
    auto unique = [&](const QString &prefix) {
        QString key = prefix;
        for (int number = 1; reserved.contains(key); ++number) key = prefix + QString::number(number);
        reserved.insert(key);
        return key;
    };
    const auto router = unique("intent");
    if (branched) {
        nodes.append(node(router, "condition", "理解任务", 320, mid - 16 * int(routes.size()),
                          "结合会话上下文理解用户的真实目标，选择相应分支。"));
        edges.append(edge(first, router));
    }
    for (int i = 0; i < routes.size(); ++i) {
        const auto route = routes.at(i).toObject();
        const auto selected = route.value("agentIds").toArray();
        QString from = branched ? router : first;
        const auto connect = [&](const QString &to) {
            if (from == router) {
                auto choice = edge(from, to, route.value("id").toString(), route.value("name").toString());
                choice.insert("trigger", route.value("trigger"));
                choice.insert("enabled", route.value("enabled"));
                edges.append(choice);
            } else {
                edges.append(edge(from, to));
            }
            from = to;
        };
        int column = 0;
        for (int j = 1; j + 1 < ordered.size(); ++j) {
            const auto original = ordered.at(j).toObject();
            const auto key = original.value("id").toString();
            if (route.contains("agentIds") && !selected.contains(key)) continue;
            auto agent = withRoutePermissions(original, route);
            const QString id = used.contains(key) ? unique("role-" + QString::number(i) + "-" + QString::number(j)) : key;
            used.insert(key);
            agent.insert("id", id);
            if (branched) {
                agent.insert("x", 635 + 290 * column++);
                agent.insert("y", 20 + i * 140);
            }
            nodes.append(agent);
            connect(id);
        }
        connect(last);
    }
    nodes.append(end);
    upgraded.insert("nodes", nodes);
    upgraded.insert("edges", edges);
    return upgraded;
}

QVector<QJsonObject> orderedAgentNodes(const QJsonObject &definition) {
    const auto nodes = definition.value("nodes").toArray();
    QHash<QString, QJsonObject> byId;
    QString first;
    for (const auto &value : nodes) {
        const auto n = value.toObject();
        const auto id = n.value("id").toString();
        if (id.isEmpty() || byId.contains(id)) return {};
        byId.insert(id, n);
        if (n.value("type") == "start") first = id;
    }
    Links links;
    for (const auto &value : definition.value("edges").toArray()) {
        const auto e = value.toObject();
        links[e.value("from").toString()].append(e.value("to").toString());
    }
    // This lists candidates, not an execution plan. Only a linear graph has
    // a single pre-determined sequence. Real visits are recorded separately.
    QStringList pending{first};
    QVector<QJsonObject> result;
    while (!pending.isEmpty()) {
        const auto key = pending.takeFirst();
        if (!byId.contains(key)) continue;
        const auto n = byId.take(key);
        if (n.value("type") == "agent" && n.value("enabled").toBool(true)) result.append(n);
        pending.append(links.value(key));
    }
    return byId.isEmpty() ? result : QVector<QJsonObject>{};
}

bool validateWorkflow(const QJsonObject &definition, const QVector<Provider> &providers, QString *error) {
    if (!definition.contains("graphVersion")) {
        const auto upgraded = upgradeWorkflow(definition, error);
        return !upgraded.isEmpty() && validateWorkflow(upgraded, providers, error);
    }
    if (definition.value("graphVersion").toInt() != 2)
        return fail(error, "不支持此工作流版本");
    if (definition.contains("routes") || definition.contains("fallback"))
        return fail(error, "新工作流请使用条件节点和连线，不能混入旧版分支配置");
    const auto nodes = definition.value("nodes").toArray();
    const auto edges = definition.value("edges").toArray();
    // A v1 graph could contain up to 64 routes, one fallback and eight agents.
    // Each branch may need its own copies of the instructions and permissions.
    if (nodes.size() < 3 || nodes.size() > 640 || edges.isEmpty() || edges.size() > 2048)
        return fail(error, "工作流需包含 3 至 640 个节点，最多 2048 条连线");
    if (QJsonDocument(definition).toJson(QJsonDocument::Compact).size() > 40 * 1024 * 1024)
        return fail(error, "工作流配置过大");
    if (definition.contains("rules") && !definition.value("rules").isObject())
        return fail(error, "工作流节点规则格式无效");
    if (!validateWorkflowRules(definition.value("rules").toObject(), error)) return false;

    QHash<QString, QString> types, names;
    QSet<QString> agents, models;
    QString startId, endId;
    for (const auto &provider : providers)
        if (!provider.model.trimmed().isEmpty()) models.insert(provider.id);
    for (const auto &value : nodes) {
        const auto n = value.toObject();
        const auto id = n.value("id").toString();
        const auto name = n.value("name").toString().trimmed();
        const auto type = n.value("type").toString();
        if (!idPattern().match(id).hasMatch() || types.contains(id))
            return fail(error, "节点 ID 无效或重复");
        if (name.isEmpty() || name.size() > 80) return fail(error, "节点名称须为 1 到 80 字");
        if (!validCoordinate(n.value("x")) || !validCoordinate(n.value("y")))
            return fail(error, name + " 的节点坐标无效");
        types.insert(id, type);
        names.insert(id, name);
        if (type == "start") {
            if (!startId.isEmpty()) return fail(error, "工作流只能有一个开始节点");
            startId = id;
        } else if (type == "end") {
            if (!endId.isEmpty()) return fail(error, "工作流只能有一个结束节点");
            endId = id;
        } else if (type == "agent") {
            if ((n.contains("enabled") && !n.value("enabled").isBool()) || !n.value("tools").isBool())
                return fail(error, name + " 的启用和工具开关必须为布尔值");
            if (!validCapabilities(n)) return fail(error, name + " 的能力清单无效或重复");
            if (n.value("enabled").toBool(true)) agents.insert(id);
        } else if (type == "loop") {
            const auto maximum = n.value("maxIterations").toInt();
            if (maximum < 1 || maximum > 1000)
                return fail(error, name + " 的循环次数必须为 1 至 1000 的整数");
            if (n.value("prompt").toString().trimmed().isEmpty())
                return fail(error, "请填写「" + name + "」的循环继续条件");
        } else if (type != "condition") {
            return fail(error, "不支持的节点类型：" + type);
        }
        if (type != "agent" && n.contains("capabilityIds"))
            return fail(error, "只有智能体节点能配置可调用能力");
        if (type == "start" || type == "end") continue;
        if ((n.contains("prompt") && !n.value("prompt").isString())
            || (n.contains("providerId") && !n.value("providerId").isString()))
            return fail(error, name + " 的提示词和模型连接须为文本");
        if (n.value("prompt").toString().size() > (type == "agent" ? 24002 : 12000))
            return fail(error, name + " 的提示词过长");
        const auto provider = n.value("providerId").toString();
        if (!provider.isEmpty() && !models.contains(provider))
            return fail(error, name + " 引用了不可用的模型连接：" + provider);
    }
    if (startId.isEmpty() || endId.isEmpty() || agents.isEmpty())
        return fail(error, "工作流需要一个开始、一个结束和至少一个已启用的智能体");

    QHash<QString, QSet<QString>> ports;
    QHash<QString, int> indegree;
    Links all, forward, chat, schedule;
    QHash<QString, QString> bodies;
    for (const auto &value : edges) {
        const auto e = value.toObject();
        const auto from = e.value("from").toString();
        const auto to = e.value("to").toString();
        const auto type = types.value(from);
        const auto port = e.contains("port") ? e.value("port").toString() : QStringLiteral("next");
        if (type.isEmpty() || !types.contains(to) || from == to || to == startId || from == endId)
            return fail(error, "连线引用的节点或方向无效");
        if (!idPattern().match(port).hasMatch() || ports.value(from).contains(port))
            return fail(error, names.value(from) + " 的输出端口无效或重复，请先断开原连线");
        if ((e.contains("enabled") && !e.value("enabled").isBool())
            || (e.contains("trigger") && !validTrigger(e.value("trigger").toString())))
            return fail(error, names.value(from) + " 的连线启用状态或触发方式无效");
        const auto trigger = e.value("trigger").toString("any");
        const bool enabled = e.value("enabled").toBool(true);
        if (type != "condition" && (!enabled || trigger != "any"))
            return fail(error, "只有条件分支能限制触发方式或停用");
        if (type == "condition") {
            if (!e.contains("port") || e.value("label").toString().trimmed().isEmpty()
                || e.value("label").toString().size() > 1500)
                return fail(error, names.value(from) + " 的分支须填写端口和不超过 1500 字的语义条件");
        } else if (type == "loop") {
            if (port != "body" && port != "exit") return fail(error, names.value(from) + " 的循环端口无效");
        } else if (port != "next") {
            return fail(error, names.value(from) + " 只能使用 next 输出");
        }
        ports[from].insert(port);
        all[from].append(to);
        if (enabled && trigger != "schedule") chat[from].append(to);
        if (enabled && trigger != "chat") schedule[from].append(to);
        if (type == "loop" && port == "body") {
            bodies.insert(from, to);
        } else {
            forward[from].append(to);
            ++indegree[to];
        }
    }
    for (const auto &value : nodes) {
        const auto id = value.toObject().value("id").toString();
        const auto type = types.value(id);
        const int count = int(ports.value(id).size());
        if (type == "condition") {
            if (count < 2) return fail(error, names.value(id) + " 至少需要两个条件分支");
            if (!chat.contains(id) || !schedule.contains(id))
                return fail(error, names.value(id) + " 在对话和定时触发下都需要可选分支");
        } else if (type == "loop") {
            if (count != 2) return fail(error, names.value(id) + " 需要连接继续和退出两个端口");
        } else if (type != "end" && count != 1) {
            return fail(error, "请连接「" + names.value(id) + "」的输出");
        }
    }
    const auto connected = reachable(all, startId);
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        if (!connected.contains(it.key())) return fail(error, "从开始无法到达「" + it.value() + "」");

    // A back edge is legal only if every traversal must spend a loop body
    // iteration. Removing those edges must leave a DAG with one sink (end).
    QStringList roots;
    for (auto it = types.cbegin(); it != types.cend(); ++it)
        if (indegree.value(it.key()) == 0) roots.append(it.key());
    int visited = 0;
    while (!roots.isEmpty()) {
        ++visited;
        const auto id = roots.takeLast();
        for (const auto &next : forward.value(id))
            if (--indegree[next] == 0) roots.append(next);
    }
    if (visited != nodes.size()) return fail(error, "存在无约束环路，请让回路经过循环节点的继续端口");
    for (const auto *links : {&chat, &schedule}) {
        if (reachable(*links, startId, agents).contains(endId))
            return fail(error, "每条从开始到结束的可执行路径都须经过已启用的智能体");
        const auto reached = reachable(*links, startId);
        for (auto it = bodies.cbegin(); it != bodies.cend(); ++it) {
            if (!reached.contains(it.key())) continue;
            if (!reachable(*links, it.value()).contains(it.key()))
                return fail(error, names.value(it.key()) + " 的循环体需要连接回此循环节点");
            if (reachable(*links, it.value(), agents).contains(it.key()))
                return fail(error, names.value(it.key()) + " 的循环体需经过已启用的智能体");
        }
    }
    return true;
}

ResolvedWorkflow resolveWorkflow(const QJsonObject &definition, const QJsonObject &capabilities,
                                 const QString &trigger) {
    auto compiled = upgradeWorkflow(definition);
    if (compiled.isEmpty()) return {};
    QStringList available;
    QJsonObject sourceNames;
    QSet<QString> reviewed{"write_file","apply_patch","run_command","start_background_job"};
    const auto builtin = capabilities.value("builtinTools").toObject();
    for (const auto &name : builtinCapabilityIds())
        if (builtin.value(name).toBool(true)) available.append(name);
    for (const auto &value : capabilities.value("sources").toArray()) {
        const auto source = value.toObject();
        if (!source.value("enabled").toBool()) continue;
        const auto key = "source_" + source.value("id").toString();
        available.append(key);
        sourceNames.insert(key, source.value("name"));
        if ((source.value("kind")=="mcp_stdio" || source.value("kind")=="api_http")
            && !source.value("readOnly").toBool()) reviewed.insert(key);
    }
    auto nodes = compiled.value("nodes").toArray();
    QJsonArray agents;
    bool decisions = false;
    for (int i = 0; i < nodes.size(); ++i) {
        auto agent = nodes.at(i).toObject();
        const auto type = agent.value("type").toString();
        if (type == "condition" || type == "loop") decisions = true;
        if (type != "agent") continue;
        const auto allowed = agent.value("capabilityIds").toArray();
        const bool enabled = agent.value("enabled").toBool(true);
        QJsonArray effective;
        QJsonObject assignedNames;
        bool mayRequireApproval = false;
        if (enabled && agent.value("tools").toBool()) {
            for (const auto &key : available) {
                if (agent.contains("capabilityIds") && !allowed.contains(key)) continue;
                effective.append(key);
                if (reviewed.contains(key)) mayRequireApproval = true;
                if (sourceNames.contains(key)) assignedNames.insert(key, sourceNames.value(key));
            }
        }
        agent.insert("capabilityIds", effective);
        nodes.replace(i, agent);
        if (!enabled) continue;
        agents.append(QJsonObject{{"id", agent.value("id")}, {"name", agent.value("name")},
                                  {"mayRequireApproval", mayRequireApproval}, {"sourceNames", assignedNames},
                                  {"capabilityIds", effective}, {"providerId", agent.value("providerId")}});
    }
    compiled.insert("nodes", nodes);
    const QJsonObject preview{{"graphVersion", 2}, {"trigger", trigger}, {"agents", agents},
                              {"requiresDecision", decisions},
                              {"reason", decisions ? "运行时由模型结合用户意图和节点上下文选择出口" : "按已连接的智能体顺序执行"},
                              {"revision", compiled.value("revision").toInt()},
                              {"ruleRevision", compiled.value("ruleRevision").toInt()},
                              {"capabilityRevision", capabilities.value("revision").toInt()}};
    return {preview, compiled};
}

} // namespace wb
