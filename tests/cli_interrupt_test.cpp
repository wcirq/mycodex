#include <workbench/store.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QTcpServer>
#include <QTemporaryDir>

namespace {
void check(bool condition, const char *message) { if (!condition) qFatal("%s", message); }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    const QString projectPath = temp.path() + "/project";
    const QString dataPath = temp.path() + "/data";
    check(QDir().mkpath(projectPath), "project directory");

    // Keep the model request open so the CLI must react to stdin while its
    // network request is still pending. No external API is involved.
    QTcpServer providerServer;
    check(providerServer.listen(QHostAddress::LocalHost), "mock provider port");
    QString sessionId;
    {
        wb::Store setup;
        check(setup.open(dataPath), "open store");
        const QString projectId = setup.addProject(projectPath, "CLI interrupt");
        const QString providerId = setup.saveProvider({{}, "Mock", "openai",
            "http://127.0.0.1:" + QString::number(providerServer.serverPort()) + "/v1", "mock-model", {}});
        check(!projectId.isEmpty() && !providerId.isEmpty(), "seed project and provider");
        sessionId = setup.addSession(projectId, "interrupt", providerId);
        check(!sessionId.isEmpty(), "seed session");
    }

    const QString executable = QCoreApplication::applicationDirPath() + "/workbench"
#ifdef Q_OS_WIN
        ".exe"
#endif
        ;
    check(QFileInfo::exists(executable), "CLI executable");
    QProcess cli;
    cli.setProgram(executable);
    cli.setArguments({"chat", sessionId, "wait for model", "--data", dataPath});
    cli.setProcessChannelMode(QProcess::MergedChannels);
    cli.start();
    check(cli.waitForStarted(5000), "start CLI");
    check(cli.write("/stop\n") > 0 && cli.waitForBytesWritten(2000), "send stop while task runs");
    if (!cli.waitForFinished(8000)) { cli.kill(); cli.waitForFinished(2000); qFatal("CLI did not stop within 8 seconds"); }
    check(cli.exitStatus() == QProcess::NormalExit && cli.exitCode() == 1, "CLI reports interrupted turn");

    wb::Store verify;
    check(verify.open(dataPath), "reopen store");
    const auto turns = verify.turns(sessionId);
    check(turns.size() == 1 && turns.first().status == "interrupted", "interrupted turn persisted");
    return 0;
}
