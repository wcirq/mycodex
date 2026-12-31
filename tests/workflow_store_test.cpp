#include <workbench/store.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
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
        const auto original = store.workflow(projectId);
        check(original.value("nodes").toArray().size() == 3
                  && wb::orderedAgentNodes(original).size() == 1, "default linear workflow");
        QString error;
        check(wb::validateWorkflow(original, store.providers(), &error), "default workflow valid");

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
        check(store.workflow(projectId).value("nodes").toArray().at(1).toObject().value("name").toString()
                  == QStringLiteral("编程助手"),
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
        const QJsonObject scheduled{{"id", "scheduled"}, {"name", "Scheduled audit"}, {"trigger", "schedule"},
                                    {"enabled", true}, {"keywords", QJsonArray{"audit"}},
                                    {"agentIds", QJsonArray{"agent-2"}}, {"capabilityIds", QJsonArray{"read_file"}}};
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
        auto invalid = published;
        invalid.insert("routes", QJsonArray{manual, manual});
        check(store.saveGlobalWorkflow(invalid, 1).isEmpty(), "reject duplicate route IDs");
        invalid = published;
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
        invalid.insert("routes", QJsonArray{});
        check(store.saveGlobalWorkflow(invalid, 1).isEmpty() && store.globalWorkflow() == published,
              "a stale node-rule revision cannot partially replace branches or rules");
    }
    {
        wb::Store store;
        check(store.open(data) && store.globalWorkflow() == published && store.workflow(projectId) == published,
              "global workflow, rules and revisions survive reopening the database");
        const auto definition = store.globalWorkflow();
        const auto scheduled = wb::resolveWorkflow(definition, {}, "AUDIT logs", "schedule").preview;
        const auto manual = wb::resolveWorkflow(definition, {}, "AUDIT logs", "chat").preview;
        const auto fallback = wb::resolveWorkflow(definition, {}, "something else", "chat").preview;
        const auto scheduledAgents = scheduled.value("agents").toArray();
        const auto manualAgents = manual.value("agents").toArray();
        const auto fallbackAgents = fallback.value("agents").toArray();
        check(scheduled.value("routeId") == "scheduled" && scheduledAgents.size() == 1
                  && scheduledAgents.first().toObject().value("id") == "agent-2"
                  && scheduledAgents.first().toObject().value("capabilityIds") == QJsonArray{"read_file"}
                  && manual.value("routeId") == "manual" && manualAgents.size() == 1
                  && manualAgents.first().toObject().value("id") == "agent-1",
              "chat and schedule select different agents for the same case-insensitive keyword");
        check(fallback.value("routeId") == "fallback" && fallbackAgents.size() == 2
                  && fallbackAgents.first().toObject().value("id") == "agent-1"
                  && fallbackAgents.last().toObject().value("id") == "agent-2"
                  && fallbackAgents.last().toObject().value("capabilityIds") == QJsonArray{},
              "disabled catch-all is skipped and fallback preserves workflow order and explicit empty tool list");
        check(store.deleteProject(projectId), "delete workflow project");
        check(store.workflow(projectId).isEmpty(), "workflow removed with project");
        check(store.globalWorkflow() == published, "deleting a project preserves the global workflow");
    }
    return 0;
}
