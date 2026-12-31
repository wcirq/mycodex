#include "../apps/desktop/backend_client.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>

namespace { void check(bool condition, const char *message) { if (!condition) { fprintf(stderr, "%s\n", message); exit(1); } } }

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp; check(temp.isValid(), "temp dir");
    check(QDir().mkpath(temp.path() + "/project"), "project dir");
    BackendClient client;
    check(client.start(temp.path() + "/data"), "start backend process");
    BackendClient competing;
    check(!competing.start(temp.path() + "/data")
              && competing.lastError().contains(QStringLiteral("数据目录正被另一个工作台后端使用")),
          "occupied data directory gives actionable startup error");
    check(client.call("initialize").value("result").toObject().value("protocolVersion").toInt() == 2, "protocol handshake");
    const auto initial = client.call("providers");
    check(initial.value("ok").toBool(), "providers rpc");
    check(client.call("modelCatalog").value("result").toArray().size() >= 12, "model catalog rpc");
    const QString projectId = client.call("addProject", {{"path", temp.path() + "/project"}}).value("result").toString();
    check(!projectId.isEmpty(), "add project rpc");
    const auto defaultWorkflowReply = client.call("getWorkflow", {{"projectId", projectId}});
    check(defaultWorkflowReply.value("ok").toBool(), "get default workflow rpc");
    QJsonObject workflow = defaultWorkflowReply.value("result").toObject();
    check(workflow.value("revision").toInt(-1) == 0 && workflow.value("graphVersion")==2
          && workflow.value("nodes").toArray().at(1).toObject().value("type")=="condition",
          "default workflow starts with a model decision");
    workflow = client.call("getDefaultWorkflow",{{"preset","direct"}}).value("result").toObject();
    QJsonArray workflowNodes = workflow.value("nodes").toArray();
    QJsonObject agent = workflowNodes.at(1).toObject();
    agent.insert("name", "审查智能体");
    agent.insert("prompt", "检查结果并给出结论");
    workflowNodes.replace(1, agent);
    workflow.insert("nodes", workflowNodes);
    const auto savedWorkflowReply = client.call("saveWorkflow", {{"projectId", projectId},
        {"definition", workflow}, {"expectedRevision", 0}});
    check(savedWorkflowReply.value("ok").toBool()
              && savedWorkflowReply.value("result").toObject().value("revision").toInt() == 1,
          "save workflow rpc");
    check(!client.call("saveWorkflow", {{"projectId", projectId}, {"definition", workflow},
                                          {"expectedRevision", 0}}).value("ok").toBool(),
          "stale workflow revision rejected");
    check(!client.call("saveWorkflow", {{"projectId", projectId}, {"definition", workflow},
                                          {"expectedRevision", static_cast<qint64>(4294967297LL)}}).value("ok").toBool(),
          "overflowed workflow revision rejected");
    const auto storedWorkflow = client.call("getWorkflow", {{"projectId", projectId}}).value("result").toObject();
    check(storedWorkflow.value("nodes").toArray().at(1).toObject().value("name") == "审查智能体",
          "saved workflow visible to desktop");
    const auto sessionResponse = client.call("addSession", {{"projectId", projectId}, {"title", "IPC"}, {"providerId", "ollama-local"}});
    if (!sessionResponse.value("ok").toBool()) fprintf(stderr, "addSession error: %s\n", qPrintable(sessionResponse.value("error").toString()));
    const QString sessionId = sessionResponse.value("result").toString();
    check(!sessionId.isEmpty(), "add session rpc");
    QFile textFile(temp.filePath("sample.txt"));
    check(textFile.open(QIODevice::WriteOnly) && textFile.write("file contents") == 13, "create upload sample");
    textFile.close();
    const auto uploaded = client.call("uploadAttachment", {{"sessionId", sessionId}, {"sourcePath", textFile.fileName()}});
    check(uploaded.value("ok").toBool() && uploaded.value("result").toObject().value("name") == "sample.txt",
          "upload attachment from local path rpc");
    const QByteArray largeData(1'200'000, 'a');
    const auto largeUpload = client.call("uploadAttachment", {{"sessionId", sessionId}, {"fileName", "large.txt"},
                                                               {"dataBase64", QString::fromLatin1(largeData.toBase64())}});
    check(largeUpload.value("ok").toBool(), "upload attachment larger than old IPC frame limit");
    const auto sessions = client.call("sessions", {{"projectId", projectId}}).value("result").toArray();
    check(sessions.size() == 1, "list sessions rpc");
    check(client.call("turns", {{"sessionId", sessionId}}).value("result").toArray().isEmpty(), "turn history rpc");
    check(client.call("events", {{"sessionId", sessionId}}).value("result").toArray().isEmpty(), "event history rpc");
    check(!client.call("active").value("result").toObject().value("busy").toBool(), "active state rpc");
    check(client.call("setPrompt", {{"scope", "base"}, {"text", "custom base"}}).value("ok").toBool(), "save base prompt rpc");
    check(client.call("getEffectivePrompt", {{"projectId", projectId}}).value("result").toString().contains("custom base"), "effective prompt rpc");
    const auto sourceReply = client.call("keySource", {{"providerId", "ollama-local"}});
    check(sourceReply.value("ok").toBool(), "key source rpc");
    check(QStringList{"local", "saved", "session", "environment"}.contains(sourceReply.value("result").toString()), "usable key source");
    check(client.call("renameProject", {{"projectId", projectId}, {"name", "Renamed project"}}).value("ok").toBool(),
          "rename project rpc");
    check(QDir().mkpath(temp.path() + "/moved"), "new project binding dir");
    check(client.call("updateProject", {{"projectId", projectId}, {"path", temp.path() + "/moved"}}).value("ok").toBool(),
          "update project path rpc");
    const auto updatedProject = client.call("project", {{"id", projectId}}).value("result").toObject();
    check(updatedProject.value("name") == "Renamed project" && updatedProject.value("path") == QDir(temp.path() + "/moved").canonicalPath(),
          "project fields updated rpc");
    check(client.call("renameSession", {{"sessionId", sessionId}, {"title", "Renamed session"}}).value("ok").toBool(),
          "rename session rpc");
    check(!client.call("branchSession", {{"sessionId", sessionId}, {"throughMessageId", -1}}).value("ok").toBool(),
          "reject invalid branch cutoff rpc");
    const QString branchId = client.call("branchSession", {{"sessionId", sessionId}}).value("result").toString();
    check(!branchId.isEmpty(), "branch session rpc");
    const auto branched = client.call("session", {{"id", branchId}}).value("result").toObject();
    check(branched.value("projectId") == projectId && branched.value("providerId") == "ollama-local",
          "branch preserves project and provider rpc");
    check(client.call("deleteSession", {{"sessionId", sessionId}}).value("ok").toBool(), "delete source session rpc");
    check(client.call("session", {{"id", branchId}}).value("result").toObject().value("id") == branchId,
          "branch independent after source deletion rpc");
    check(client.call("deleteProject", {{"projectId", projectId}}).value("ok").toBool(), "delete project rpc");
    check(client.call("sessions", {{"projectId", projectId}}).value("result").toArray().isEmpty(),
          "project session cascade rpc");
    check(QDir(temp.path() + "/moved").exists(), "project files survive rpc delete");
    // Only synthetic in-memory values, in unique, test-owned slots. No model request.
    const auto slot=QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto addModel=[&](QString name,QString ref,QString id={}) {
        const QJsonObject config{{"id",id},{"name",name},{"model",name},{"kind","openai"},
              {"url","http://127.0.0.1:1/v1"},{"credentialRef",ref},{"platformId","aggregator"}};
        const auto reply=client.call("saveProvider",{{"provider",config}});
        check(reply.value("ok").toBool(),"save aggregate model");
        return reply.value("result").toString();
    };
    auto source=[&](const QString &id){return client.call("keySource",{{"providerId",id}}).value("result").toString();};
    const auto first=addModel("model-A",slot), second=addModel("model-B",slot);
    check(client.call("setProviderKey",{{"providerId",first},{"key","in-memory-fixture"},{"persist",false}})
              .value("ok").toBool() && source(first)=="session" && source(second)=="session","shared in-memory slot");
    check(addModel("model-A",slot+"-independent",first)==first && source(first)=="missing" && source(second)=="session",
          "moving one model leaves the shared key with its original slot");
    check(client.call("clearProviderKey",{{"providerId",second}}).value("ok").toBool()
              && source(second)=="missing" && source(first)=="missing","clearing shared slot");
    return 0;
}
