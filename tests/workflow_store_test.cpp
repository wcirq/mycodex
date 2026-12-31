#include <workbench/store.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

QJsonObject changed(QJsonObject graph, const QString &field, int index, const QString &key, const QJsonValue &value) {
    auto items = graph.value(field).toArray();
    auto item = items.at(index).toObject();
    item.insert(key, value);
    items.replace(index, item);
    graph.insert(field, items);
    return graph;
}

QJsonObject byId(const QJsonArray &array, const QString &id) {
    for (const auto &value : array)
        if (value.toObject().value("id") == id) return value.toObject();
    return {};
}

QJsonObject byPort(const QJsonObject &graph, const QString &port) {
    for (const auto &value : graph.value("edges").toArray())
        if (value.toObject().value("port") == port) return value.toObject();
    return {};
}

void verifyGraphValidation() {
    const auto split = wb::defaultWorkflow();
    const auto direct = wb::directWorkflow();
    const auto loop = wb::loopWorkflow();
    const auto team = wb::teamWorkflow();
    check(wb::validateWorkflow(split,{}) && wb::validateWorkflow(direct,{})
              && wb::validateWorkflow(loop,{}) && wb::validateWorkflow(team,{}), "all templates validate");
    check(wb::validateWorkflow(changed(direct, "edges", 0, "port", QJsonValue(QJsonValue::Undefined)), {}),
          "ordinary links default to the next output");
    check(!wb::validateWorkflow(changed(split, "edges", 1, "port", "computer"), {}),
          "one wire per output even with different targets");
    check(!wb::validateWorkflow(changed(split, "edges", 1, "label", " "), {}),
          "each semantic choice has a condition");
    check(!wb::validateWorkflow(changed(split, "edges", 1, "to", "end"), {}),
          "no enabled path can bypass all agents");
    check(!wb::validateWorkflow(changed(split, "nodes", 1, "providerId", "unconfigured"), {}),
          "decision model references are checked");
    check(!wb::validateWorkflow(changed(split, "nodes", 2, "enabled", false), {}),
          "skipping a disabled agent cannot leave a path without an answer");
    auto parallel = split;
    auto edges = parallel.value("edges").toArray();
    edges.append(QJsonObject{{"from","intent"}, {"to","developer"}, {"port","audit"}, {"label","Review code"}});
    parallel.insert("edges", edges);
    check(wb::validateWorkflow(parallel, {}), "two distinct output ports can share a target");
    for (int i = 1; i <= 4; ++i) parallel = changed(parallel,"edges",i,"trigger","schedule");
    parallel = changed(parallel, "edges", 9, "enabled", false);
    check(!wb::validateWorkflow(parallel, {}), "an enabled output is required for both triggers");
    check(!wb::validateWorkflow(changed(loop, "nodes", 2, "maxIterations", 0), {})
              && !wb::validateWorkflow(changed(loop, "nodes", 2, "maxIterations", 1001), {})
              && !wb::validateWorkflow(changed(loop, "nodes", 2, "maxIterations", 2.5), {}),
          "loop bounds must be integral and finite");
    check(!wb::validateWorkflow(changed(loop, "edges", 3, "to", "end"), {}),
          "the loop body needs a return route");
    check(!wb::validateWorkflow(changed(loop, "edges", 4, "to", "draft"), {}),
          "cycles cannot bypass the bounded loop output");
    check(!wb::validateWorkflow(changed(loop, "edges", 4, "port", "other"), {}),
          "loop must have both body and exit ports");
    check(!wb::validateWorkflow(changed(team, "edges", 0, "to", "implement"), {}),
          "all workflow nodes must be reachable");
    auto mixed = split;
    mixed.insert("routes", QJsonArray{});
    check(!wb::validateWorkflow(mixed, {}), "reject conflicting graph representations");
    check(!wb::validateWorkflow(changed(split, "nodes", 1, "capabilityIds", QJsonArray{"run_command"}), {}),
          "decision nodes cannot be granted tools");
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    verifyGraphValidation();
    QTemporaryDir temp;
    check(temp.isValid(), "workflow temporary directory");
    check(QDir().mkpath(temp.path() + "/project"), "workflow project directory");
    const QString data = temp.path() + "/data";
    QString projectId;
    QJsonObject published;
    {
        wb::Store store;
        check(store.open(data), "open workflow database");
        projectId = store.addProject(temp.path() + "/project", "Workflow");
        check(!projectId.isEmpty(), "create workflow project");
        check(store.workflow(projectId).value("revision").toInt(-1) == 0, "default workflow revision");
        const auto standard = store.workflow(projectId);
        check(standard.value("graphVersion") == 2 && byId(standard.value("nodes").toArray(), "intent").value("type") == "condition"
                  && wb::orderedAgentNodes(standard).size() == 4, "default role selection workflow");
        QString error;
        check(wb::validateWorkflow(standard, store.providers(), &error), "default workflow valid");
        const auto preview = wb::resolveWorkflow(standard, store.capabilityConfig(), "chat").preview;
        check(preview.value("requiresDecision").toBool() && !preview.contains("routeId")
                  && byId(preview.value("agents").toArray(),"researcher").value("capabilityIds") == QJsonArray{"ask_user","source_web"},
              "static preview resolves permissions without classifying user text");
        const auto original = wb::directWorkflow();

        const auto providerId = store.saveProvider({{}, "Reviewer", "openai", "https://example.test/v1", "test-model", {}});
        check(!providerId.isEmpty(), "create workflow provider");
        QJsonObject edited = original;
        QJsonArray nodes = edited.value("nodes").toArray();
        QJsonObject agent = nodes.at(1).toObject();
        agent.insert("name", QStringLiteral("审查智能体"));
        agent.insert("providerId", providerId);
        agent.insert("prompt", QStringLiteral("检查代码并给出结论"));
        agent.insert("tools", false);
        nodes.replace(1, agent);
        edited.insert("nodes", nodes);
        check(store.workflow(projectId) == standard,
              "editor changes are not persisted before save");
        const QJsonObject saved = store.saveWorkflow(projectId, edited, 0);
        check(saved.value("revision").toInt() == 1 && store.workflow(projectId) == saved,
              "save and read workflow revision 1");
        check(store.saveWorkflow(projectId, original, 0).isEmpty()
                  && store.lastError().contains("其他窗口"), "reject stale revision");

        QJsonObject invalid = saved;
        QJsonArray edges = invalid.value("edges").toArray();
        edges.replace(1, QJsonObject{{"from", "agent-1"}, {"to", "start"}});
        invalid.insert("edges", edges);
        check(store.saveWorkflow(projectId, invalid, 1).isEmpty(), "reject cyclic workflow");
        invalid = saved;
        nodes = invalid.value("nodes").toArray();
        agent = nodes.at(1).toObject();
        agent.insert("providerId", "missing-provider");
        nodes.replace(1, agent);
        invalid.insert("nodes", nodes);
        check(store.saveWorkflow(projectId, invalid, 1).isEmpty(), "reject unknown agent provider");
        check(store.workflow(projectId).value("revision").toInt() == 1, "invalid edit leaves saved workflow intact");

        QJsonObject twoAgent = saved;
        nodes = twoAgent.value("nodes").toArray();
        nodes.insert(2, QJsonObject{{"id", "agent-2"}, {"type", "agent"},
                                    {"name", QStringLiteral("实现智能体")}, {"providerId", ""},
                                    {"prompt", QStringLiteral("根据审查结果完成修改")}, {"tools", true},
                                    {"x", 450}, {"y", 120}});
        twoAgent.insert("nodes", nodes);
        twoAgent.insert("edges", QJsonArray{QJsonObject{{"from", "start"}, {"to", "agent-1"}},
                                            QJsonObject{{"from", "agent-1"}, {"to", "agent-2"}},
                                            QJsonObject{{"from", "agent-2"}, {"to", "end"}}});
        check(wb::orderedAgentNodes(twoAgent).size() == 2, "ordered multi-agent route");
        twoAgent = changed(twoAgent, "nodes", 2, "capabilityIds", QJsonArray{"read_file", "list_files"});
        twoAgent = changed(twoAgent, "nodes", 2, "x", 486.75);
        twoAgent = changed(twoAgent, "nodes", 2, "y", -135);
        check(store.saveWorkflow(projectId, twoAgent, 1).value("revision").toInt() == 2,
              "save two-agent workflow");

        const QString sessionId = store.addSession(projectId, "Branch", providerId);
        check(!sessionId.isEmpty(), "create workflow session");
        const QString firstTurn = store.beginTurn(sessionId, "first"), secondTurn = store.beginTurn(sessionId, "second");
        check(!firstTurn.isEmpty() && !secondTurn.isEmpty(), "create turns for scoped event reads");
        check(store.appendEvent(firstTurn, "item.started", {{"text", "first"}}) > 0
                  && store.appendEvent(secondTurn, "item.started", {{"text", "second"}}) > 0,
              "write events for two turns");
        const auto scopedEvents = store.events(sessionId, 0, 500, secondTurn);
        check(scopedEvents.size() == 1 && scopedEvents.first().turnId == secondTurn
                  && scopedEvents.first().data.value("text") == "second",
              "turn scoped event query skips earlier session events");
        check(store.appendMessage(sessionId, "user", "Task", {}) > 0, "workflow branch user");
        const qint64 internal = store.appendMessage(sessionId, "assistant", "Internal handoff",
                                                       {{"workflow_internal", true}, {"agent_id", "agent-1"}});
        check(internal > 0 && store.appendMessage(sessionId, "assistant", "Final", {}) > 0,
              "workflow branch agent messages");
        check(store.branchSession(sessionId, {}, internal).isEmpty(), "reject branch at internal agent message");
        const QString branchId = store.branchSession(sessionId);
        const auto branchMessages = store.messages(branchId);
        check(branchMessages.size() == 2 && branchMessages.last().content == "Final",
              "branch omits internal handoff");
    }
    {
        wb::Store store;
        check(store.open(data), "reopen workflow database");
        check(store.workflow(projectId).value("revision").toInt() == 2
                  && wb::orderedAgentNodes(store.workflow(projectId)).size() == 2,
              "workflow persists across restart");

        auto definition = store.workflow(projectId);
        check(byId(definition.value("nodes").toArray(), "agent-2").value("x") == 486.75
                  && byId(definition.value("nodes").toArray(), "agent-2").value("y") == -135,
              "drag coordinates survive reopening");
        definition.remove("graphVersion");
        check(wb::upgradeWorkflow(definition).value("nodes") == definition.value("nodes"),
              "linear migration keeps layout, agent settings and IDs");
        const QJsonObject scheduled{{"id", "scheduled"}, {"name", "Scheduled audit"}, {"trigger", "schedule"},
                                    {"enabled", true}, {"keywords", QJsonArray{"audit"}},
                                    {"agentIds", QJsonArray{"agent-2"}}, {"capabilityIds", QJsonArray{"read_file","run_command"}},
                                    {"prompt","CHECK_AUDIT_REPORT"}};
        const QJsonObject manual{{"id", "manual"}, {"name", "Manual audit"}, {"trigger", "chat"},
                                 {"enabled", true}, {"keywords", QJsonArray{"audit"}}, {"agentIds", QJsonArray{"agent-1"}}};
        const QJsonObject disabled{{"id", "disabled"}, {"name", "Disabled"}, {"trigger", "any"},
                                   {"enabled", false}, {"keywords", QJsonArray{}}};
        definition.insert("routes", QJsonArray{disabled, scheduled, manual});
        definition.insert("fallback", QJsonObject{{"name", "Other"}, {"agentIds", QJsonArray{"agent-2", "agent-1"}},
                                                   {"capabilityIds", QJsonArray{}}});
        definition.insert("rules", QJsonObject{{"judge", "CHECK_RESULTS_BEFORE_FINISH"}});
        published = store.saveGlobalWorkflow(definition, 0);
        check(published.value("revision").toInt() == 1 && published.value("ruleRevision").toInt() == 1
                  && store.workflow(projectId) == published && store.globalWorkflow() == published,
              "publishing a workflow atomically installs its branches, agents and node rules");
        auto invalid = definition;
        invalid.insert("routes", QJsonArray{manual, manual});
        check(store.saveGlobalWorkflow(invalid, 1).isEmpty(), "reject duplicate route IDs");
        invalid = definition;
        auto broken = scheduled;
        broken.insert("agentIds", QJsonArray{"deleted-agent"});
        invalid.insert("routes", QJsonArray{broken});
        check(store.saveGlobalWorkflow(invalid, 1).isEmpty(), "reject missing route agent");
        broken = scheduled;
        broken.insert("capabilityIds", QJsonArray{"source_missing"});
        invalid.insert("routes", QJsonArray{broken});
        check(store.saveGlobalWorkflow(invalid, 1).isEmpty(), "reject missing route source");
        invalid = published;
        invalid.insert("ruleRevision", 0);
        invalid.insert("rules", QJsonObject{{"model", "STALE_RULE"}});
        check(store.saveGlobalWorkflow(invalid, 1).isEmpty() && store.globalWorkflow() == published,
              "a stale node-rule revision cannot partially replace branches or rules");
    }
    {
        wb::Store store;
        check(store.open(data) && store.globalWorkflow() == published && store.workflow(projectId) == published,
              "global workflow, rules and revisions survive reopening the database");
        const auto definition = store.globalWorkflow();
        check(definition.value("graphVersion") == 2 && !definition.contains("routes")
                  && !QJsonDocument(definition).toJson().contains("keywords"),
              "old saved rules become graph nodes and semantic choices");
        const auto scheduled = byPort(definition, "scheduled");
        const auto manual = byPort(definition, "manual");
        const auto fallback = byPort(definition, "fallback");
        const auto disabled = byPort(definition, "disabled");
        const auto nodes = definition.value("nodes").toArray();
        const auto scheduledAgent = byId(nodes, scheduled.value("to").toString());
        const auto manualAgent = byId(nodes, manual.value("to").toString());
        const auto fallbackAgent = byId(nodes, fallback.value("to").toString());
        check(scheduled.value("trigger") == "schedule" && manual.value("trigger") == "chat"
                  && !disabled.value("enabled").toBool(true) && !manualAgent.value("tools").toBool(true)
                  && scheduledAgent.value("prompt").toString().contains("CHECK_AUDIT_REPORT")
                  && scheduledAgent.value("capabilityIds") == QJsonArray{"read_file"},
              "migration preserves triggers, disabled choices, role instructions and least privilege");
        check(fallbackAgent.value("name") == manualAgent.value("name")
                  && fallbackAgent.value("capabilityIds") == QJsonArray{},
              "fallback keeps workflow order and explicit empty permissions");
        auto muted = store.capabilityConfig();
        muted.insert("builtinTools", QJsonObject{{"read_file", false}});
        const auto resolved = wb::resolveWorkflow(definition, muted, "schedule");
        check(byId(resolved.definition.value("nodes").toArray(), scheduled.value("to").toString())
                  .value("capabilityIds") == QJsonArray{}
                  && resolved.definition.value("edges") == definition.value("edges"),
              "global settings still filter migrated permissions without rewriting edges");
        check(store.deleteProject(projectId), "delete workflow project");
        check(store.workflow(projectId).isEmpty(), "workflow removed with project");
        check(store.globalWorkflow() == published, "deleting a project preserves the global workflow");
    }
    return 0;
}
