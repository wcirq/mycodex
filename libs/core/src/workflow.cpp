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
    const QJsonArray routes{
        QJsonObject{{"id", "programming"}, {"name", "编程"}, {"enabled", true}, {"trigger", "any"},
                    {"keywords", QJsonArray{"代码", "编程", "编译", "重构", "单元测试", "修复 bug", "写个脚本", "写一个脚本", "写段python", "debug", "implement"}},
                    {"prompt", "先定位相关代码和约束，再实施必要改动、验证结果。只需讲解时直接回答。"}},
        QJsonObject{{"id", "computer"}, {"name", "电脑操作"}, {"enabled", true}, {"trigger", "any"},
                    {"keywords", QJsonArray{"打开软件", "打开应用", "操作电脑", "安装软件", "整理文件", "备份", "下载", "运行命令"}},
                    {"prompt", "先确认目标、权限和可用工具。操作前核对路径和影响范围，完成后按实际观察核实结果。"}},
        QJsonObject{{"id", "knowledge"}, {"name", "知识检索"}, {"enabled", true}, {"trigger", "any"},
                    {"keywords", QJsonArray{"搜下", "搜一下", "搜索", "查一下", "查下", "检索", "查资料", "知识库", "联网", "search"}},
                    {"prompt", "按用户要求选择资料来源。公开资料优先用可用的联网搜索，内部资料先查对应知识库。核实同名歧义并给出来源，检索失败时如实说明。"}}
    };
    return QJsonObject{{"revision", 0}, {"nodes", nodes}, {"edges", edges}, {"routes", routes},
                       {"fallback", QJsonObject{{"name", "其他请求"}, {"prompt", ""}}}};
}

QJsonObject specialistWorkflow(const QJsonObject &capabilities) {
    auto definition = defaultWorkflow();
    auto routes = definition.value("routes").toArray();
    const auto base = definition.value("nodes").toArray();
    QJsonArray nodes{base.first()}, edges;
    const auto builtins=QJsonArray::fromStringList(builtinCapabilityIds());
    QJsonArray coding = builtins, desktop = builtins, knowledge{"ask_user"};
    for (const auto &value : capabilities.value("sources").toArray()) {
        const auto source=value.toObject();
        if (!source.value("enabled").toBool()) continue;
        const auto name="source_"+source.value("id").toString();
        const auto type=source.value("kind").toString();
        const bool query = type=="web_search" || type=="skills" || type=="crawler" ||
                           type=="knowledge_http" || type=="vector_http" || type=="database_sqlite" ||
                           ((type=="api_http" || type=="mcp_stdio") && source.value("readOnly").toBool());
        if (query) knowledge.append(name);
        if (query || type=="git" || type=="download") coding.append(name);
        if (type=="download" || type=="skills" || type=="mcp_stdio" || type=="api_http")
            desktop.append(name);
    }
    const auto agent = [&](QString id, QString name, QString role, const QJsonArray &tools) {
        auto item=base.at(1).toObject();
        item.insert("id",id);
        item.insert("name",name);
        item.insert("prompt",role);
        item.insert("capabilityIds",tools);
        item.insert("x",40+int(nodes.size())*270);
        nodes.append(item);
    };
    agent("developer","编程助手","先阅读项目约束和相关文件，保留用户改动，提供验证证据。",coding);
    agent("operator","操作助手","检查操作环境，确认高影响动作的目标，报告实际操作结果。",desktop);
    agent("researcher","资料助手","优先使用与问题匹配的检索工具。区分查到的事实与推断，列出来源。",knowledge);
    // Free-form requests may be follow-ups to a previous task. Keep all currently
    // configured options available to this role without auto-granting future sources.
    QJsonArray general=coding;
    for (const auto &name : desktop) if (!general.contains(name)) general.append(name);
    agent("general","通用助手","简单问题直接回答。结合上下文识别后续请求，信息不足时先澄清。",general);
    auto end=base.last().toObject();
    end.insert("x",40+int(nodes.size())*270);
    nodes.append(end);
    for (int i=1; i<nodes.size(); ++i)
        edges.append(QJsonObject{{"from",nodes.at(i-1).toObject().value("id")},{"to",nodes.at(i).toObject().value("id")}});
    const QHash<QString,QString> roles{{"programming","developer"},{"computer","operator"},{"knowledge","researcher"}};
    for (int i=0; i<routes.size(); ++i) {
        auto route=routes.at(i).toObject();
        route.insert("agentIds",QJsonArray{roles.value(route.value("id").toString())});
        routes.replace(i,route);
    }
    auto fallback=definition.value("fallback").toObject();
    fallback.insert("agentIds",QJsonArray{"general"});
    definition.insert("fallback",fallback);
    definition.insert("routes",routes);
    definition.insert("nodes",nodes);
    definition.insert("edges",edges);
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

namespace {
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

bool validateBranches(const QJsonObject &definition, const QSet<QString> &agents,
                      const QSet<QString> &enabledAgents, QString *error) {
    QJsonArray routes = definition.value("routes").toArray();
    if ((definition.contains("routes") && !definition.value("routes").isArray()) || routes.size() > 64)
        return fail(error, "工作流分支必须是一个数组，最多 64 个");
    const int count = routes.size();
    if (definition.contains("fallback")) routes.append(definition.value("fallback"));
    QSet<QString> ids{"fallback"};
    static const QRegularExpression idPattern("^[A-Za-z0-9_-]{1,64}$");
    for (int i = 0; i < routes.size(); ++i) {
        const auto route = routes.at(i).toObject();
        const bool fallback = i == count;
        const QString name = route.value("name").toString().trimmed();
        if (name.isEmpty() || name.size() > 80) return fail(error, "工作流分支名称须为 1 到 80 字");
        if (route.contains("prompt") && (!route.value("prompt").isString() || route.value("prompt").toString().size() > 12000))
            return fail(error, name + " 的指令须为不超过 12000 字的文本");
        if (!validCapabilities(route)) return fail(error, name + " 的能力清单无效或重复");
        if (!fallback) {
            const auto id = route.value("id").toString();
            if (!idPattern.match(id).hasMatch() || ids.contains(id)) return fail(error, "工作流分支 ID 无效或重复");
            ids.insert(id);
            const auto trigger = route.value("trigger").toString();
            if (!route.value("enabled").isBool() || (trigger != "any" && trigger != "chat" && trigger != "schedule"))
                return fail(error, name + " 的启用状态或触发方式无效");
            const auto keywords = route.value("keywords").toArray();
            if (!route.value("keywords").isArray() || keywords.size() > 64)
                return fail(error, name + " 的关键词须为数组，最多 64 个");
            for (const auto &word : keywords)
                if (word.toString().trimmed().isEmpty() || word.toString().size() > 120)
                    return fail(error, name + " 的单个关键词须为 1 到 120 字");
        }
        if (!route.contains("agentIds")) continue;
        if (!route.value("agentIds").isArray()) return fail(error, name + " 的智能体选择须为数组");
        QSet<QString> selected;
        for (const auto &agent : route.value("agentIds").toArray()) {
            const QString id = agent.toString();
            if (!agents.contains(id) || selected.contains(id))
                return fail(error, name + " 引用了不存在或重复的智能体");
            selected.insert(id);
        }
        if (!selected.intersects(enabledAgents) && (fallback || route.value("enabled").toBool()))
            return fail(error, name + " 至少需要一个已启用的智能体");
    }
    return true;
}
} // namespace

bool validateWorkflow(const QJsonObject &definition, const QVector<Provider> &providers, QString *error) {
    const QJsonArray nodes = definition.value("nodes").toArray();
    const QJsonArray edges = definition.value("edges").toArray();
    if (nodes.size() < 3 || nodes.size() > 10 || edges.size() != nodes.size() - 1)
        return fail(error, QStringLiteral("工作流须包含开始、1 到 8 个智能体和结束节点"));
    if (QJsonDocument(definition).toJson(QJsonDocument::Compact).size() > 512 * 1024)
        return fail(error, QStringLiteral("工作流配置超过 512 KiB"));
    const QRegularExpression idPattern("^[A-Za-z0-9_-]{1,64}$");
    QHash<QString, QString> types;
    QHash<QString, int> incoming;
    QHash<QString, int> outgoing;
    int startCount = 0, endCount = 0;
    QSet<QString> agents, enabledAgents;
    if (definition.contains("rules") && !definition.value("rules").isObject())
        return fail(error, "工作流节点规则格式无效");
    if (!validateWorkflowRules(definition.value("rules").toObject(), error)) return false;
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
            agents.insert(id);
            if (node.contains("enabled") && !node.value("enabled").isBool())
                return fail(error, QStringLiteral("智能体启用状态须为布尔值"));
            if (node.value("enabled").toBool(true)) enabledAgents.insert(id);
            if (!validCapabilities(node)) return fail(error, QStringLiteral("智能体能力清单无效或重复"));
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
    if (startCount != 1 || endCount != 1 || agents.isEmpty() || agents.size() > 8 || enabledAgents.isEmpty())
        return fail(error, QStringLiteral("工作流须有一个开始、一个结束和 1 到 8 个智能体，至少启用一个智能体"));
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
            return fail(error, QStringLiteral("智能体顺序须从开始连到结束，请在工作流分支中配置要运行的智能体"));
    }
    if (orderedAgentNodes(definition).size() != agents.size())
        return fail(error, QStringLiteral("工作流包含环路或不可到达节点"));
    return validateBranches(definition, agents, enabledAgents, error);
}

ResolvedWorkflow resolveWorkflow(const QJsonObject &definition, const QJsonObject &capabilities,
                                 const QString &prompt, const QString &trigger, const QString &inspectRouteId) {
    const bool inspecting = !inspectRouteId.isEmpty();
    QString routeId = "fallback", reason = "未命中已启用分支，使用默认分支";
    auto branch = definition.value("fallback").toObject();
    for (const auto &value : definition.value("routes").toArray()) {
        const auto candidate = value.toObject();
        if (inspecting) {
            if (candidate.value("id") != inspectRouteId) continue;
        } else {
            const auto source = candidate.value("trigger").toString();
            if (!candidate.value("enabled").toBool() || (source != "any" && source != trigger)) continue;
            const auto keywords = candidate.value("keywords").toArray();
            QString matched;
            for (const auto &word : keywords) {
                const QString term = word.toString().trimmed();
                if (prompt.contains(term, Qt::CaseInsensitive)) { matched = term; break; }
            }
            if (!keywords.isEmpty() && matched.isEmpty()) continue;
            reason = trigger == "schedule" ? QStringLiteral("定时任务") : QStringLiteral("对话");
            reason += matched.isEmpty() ? QStringLiteral("符合分支触发条件，未限制关键词")
                                        : QStringLiteral("命中关键词「%1」").arg(matched);
        }
        branch = candidate;
        routeId = candidate.value("id").toString();
        break;
    }
    if (inspecting && inspectRouteId != routeId) return {};
    if (inspecting) reason = "查看指定分支的配置，未执行匹配";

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
    QJsonObject start, end;
    for (const auto &value : definition.value("nodes").toArray()) {
        const auto node = value.toObject();
        if (node.value("type") == "start") start = node;
        if (node.value("type") == "end") end = node;
    }
    QJsonArray nodes{start}, edges, agents;
    const auto selectedAgents = branch.value("agentIds").toArray();
    const auto selectedTools = branch.value("capabilityIds").toArray();
    for (auto agent : orderedAgentNodes(definition)) {
        if (!agent.value("enabled").toBool(true)
            || (branch.contains("agentIds") && !selectedAgents.contains(agent.value("id")))) continue;
        const auto allowed = agent.value("capabilityIds").toArray();
        QJsonArray effective;
        if (agent.value("tools").toBool()) {
            for (const auto &name : available)
                if ((!branch.contains("capabilityIds") || selectedTools.contains(name))
                    && (!agent.contains("capabilityIds") || allowed.contains(name)))
                    effective.append(name);
        }
        agent.insert("capabilityIds", effective);
        bool mayRequireApproval=false;
        QJsonObject assignedNames;
        for (const auto &id : effective) {
            const auto key = id.toString();
            if (reviewed.contains(key)) mayRequireApproval=true;
            if (sourceNames.contains(key)) assignedNames.insert(key,sourceNames.value(key));
        }
        agents.append(QJsonObject{{"id", agent.value("id")}, {"name", agent.value("name")},
                                  {"mayRequireApproval", mayRequireApproval}, {"sourceNames", assignedNames},
                                  {"capabilityIds", effective}, {"providerId", agent.value("providerId")}});
        nodes.append(agent);
    }
    nodes.append(end);
    for (int i = 1; i < nodes.size(); ++i)
        edges.append(QJsonObject{{"from", nodes.at(i - 1).toObject().value("id")}, {"to", nodes.at(i).toObject().value("id")}});
    const auto name = branch.value("name").toString("其他请求");
    QJsonObject preview{{"routeId", routeId}, {"routeName", name}, {"reason", reason}, {"trigger", trigger},
                        {"agents", agents}, {"revision", definition.value("revision").toInt()},
                        {"ruleRevision", definition.value("ruleRevision").toInt()},
                        {"capabilityRevision", capabilities.value("revision").toInt()}};
    if (inspecting) preview.insert("inspecting", true);
    QJsonObject path{{"revision", preview.value("revision")}, {"routeId", routeId}, {"routeName", name},
                     {"nodes", nodes}, {"edges", edges}};
    return {preview, path, branch.value("prompt").toString().trimmed()};
}

} // namespace wb
