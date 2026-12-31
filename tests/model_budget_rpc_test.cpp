#include <rpc_client.hpp>

#include <QCoreApplication>
#include <QJsonArray>
#include <QTemporaryDir>

namespace {
void check(bool condition, const char *message) {
    if (!condition) qFatal("%s", message);
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    check(temporary.isValid(), "temporary data directory");
    const QString dataDirectory = temporary.path() + "/data";

    {
        RpcClient client;
        check(client.startOwned(dataDirectory), "start backend");
        const QJsonObject handshake = client.call("initialize");
        check(handshake.value("ok").toBool()
                  && handshake.value("result").toObject().value("capabilities").toArray()
                         .contains(QStringLiteral("modelCallCheckpointV1")) == false,
              "fixed checkpoint capability no longer advertised");
        const QJsonObject initial = client.call("getModelCallCheckpoint");
        check(initial.value("ok").toBool() && initial.value("result").toInt(-1) == 0,
              "legacy checkpoint query reports disabled");
        check(!client.call("setModelCallCheckpoint", {{"limit", 60}}).value("ok").toBool(),
              "fixed checkpoint cannot be re-enabled");
        check(!client.call("continueModelCalls", {{"turnId", "missing"}, {"additional", 20}})
                   .value("ok").toBool(),
              "cannot continue a missing turn");
    }

    {
        RpcClient client;
        check(client.startOwned(dataDirectory), "restart backend");
        check(client.call("getModelCallCheckpoint").value("result").toInt(-1) == 0,
              "checkpoint stays disabled across backend restart");
    }
    return 0;
}
