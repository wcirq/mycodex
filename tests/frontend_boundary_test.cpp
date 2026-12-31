#include "../apps/desktop/backend_client.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <stdexcept>

namespace {
void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

class ManagedProcess final : public QProcess {
public:
    using QProcess::QProcess;
    ~ManagedProcess() override {
        if (state() == QProcess::NotRunning) return;
        terminate();
        if (!waitForFinished(2000)) {
            kill();
            waitForFinished(2000);
        }
    }
};

QString executable(const QString &name) {
    return QCoreApplication::applicationDirPath() + '/' + name
#ifdef Q_OS_WIN
        + QStringLiteral(".exe")
#endif
        ;
}

QJsonObject rpc(QLocalSocket &socket, qint64 id, const QString &method,
                const QJsonObject &params = {}) {
    const QJsonObject command{{"id", id}, {"method", method}, {"params", params}};
    const QByteArray request = QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n';
    require(socket.write(request) == request.size() && socket.waitForBytesWritten(2000),
            "write headless RPC request");
    QElapsedTimer timer;
    timer.start();
    QByteArray buffer;
    while (timer.elapsed() < 5000) {
        if (!socket.bytesAvailable() && !socket.waitForReadyRead(200)) continue;
        buffer += socket.readAll();
        int newline = -1;
        while ((newline = buffer.indexOf('\n')) >= 0) {
            const QByteArray line = buffer.left(newline);
            buffer.remove(0, newline + 1);
            const QJsonDocument document = QJsonDocument::fromJson(line);
            if (!document.isObject()) continue;
            const QJsonObject answer = document.object();
            if (answer.value("id").toInteger() == id) return answer;
        }
    }
    throw std::runtime_error("headless RPC response timed out");
}

bool awaitEvent(QLocalSocket &socket, const QString &name) {
    QElapsedTimer timer;
    timer.start();
    QByteArray buffer;
    while (timer.elapsed() < 3000) {
        if (!socket.bytesAvailable() && !socket.waitForReadyRead(100)) continue;
        buffer += socket.readAll();
        int newline = -1;
        while ((newline = buffer.indexOf('\n')) >= 0) {
            const QJsonObject value = QJsonDocument::fromJson(buffer.left(newline)).object();
            buffer.remove(0, newline + 1);
            if (value.value("event").toString() == name) return true;
        }
    }
    return false;
}

QString runTui(const QStringList &arguments) {
    ManagedProcess tui;
    tui.setProgram(executable("workbench"));
    tui.setArguments(arguments);
    tui.setProcessChannelMode(QProcess::MergedChannels);
    tui.start();
    require(tui.waitForStarted(5000), "start TUI frontend");
    require(tui.waitForFinished(10000), "TUI frontend returned");
    const QString output = QString::fromUtf8(tui.readAll());
    if (tui.exitStatus() != QProcess::NormalExit || tui.exitCode() != 0) {
        fprintf(stderr, "TUI output: %s\n", qPrintable(output));
        throw std::runtime_error("TUI frontend failed");
    }
    return output;
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir temp;
        require(temp.isValid(), "temporary data directory");
        const QString projectPath = temp.path() + "/project";
        const QString dataPath = temp.path() + "/data";
        require(QDir().mkpath(projectPath), "temporary project directory");
        require(QFileInfo::exists(executable("workbenchd")), "headless backend executable");
        require(QFileInfo::exists(executable("workbench")), "TUI frontend executable");

        const QString socketName = "workbench-boundary-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        ManagedProcess daemon;
        daemon.setProgram(executable("workbenchd"));
        daemon.setArguments({"serve", "--socket", socketName, "--data", dataPath});
        daemon.start();
        require(daemon.waitForStarted(5000), "start headless backend");
        daemon.closeWriteChannel(); // The backend must not depend on terminal input.
        QLocalSocket raw;
        QElapsedTimer connectTimer;
        connectTimer.start();
        while (raw.state() != QLocalSocket::ConnectedState && connectTimer.elapsed() < 5000) {
            raw.connectToServer(socketName);
            if (raw.waitForConnected(250)) break;
            raw.abort();
            QThread::msleep(25);
        }
        require(raw.state() == QLocalSocket::ConnectedState, "headless local RPC socket accepts clients");
        const QJsonObject handshake = rpc(raw, 1, "initialize");
        require(handshake.value("ok").toBool()
                    && handshake.value("result").toObject().value("protocolVersion").toInt() == 2,
                "headless service exposes versioned frontend contract");
        const QJsonObject created = rpc(raw, 2, "addProject", {{"path", projectPath},
                                                                {"name", "Frontend boundary sentinel"}});
        const QString projectId = created.value("result").toString();
        require(created.value("ok").toBool() && !projectId.isEmpty(), "headless service owns project CRUD");

        ManagedProcess contender;
        contender.setProgram(executable("workbenchd"));
        contender.setArguments({"serve", "--socket", socketName + "-second", "--data", dataPath});
        contender.start();
        require(contender.waitForStarted(5000), "start competing headless process");
        require(contender.waitForFinished(8000) && contender.exitCode() != 0,
                "second backend cannot write same data directory concurrently");

        // A second frontend connects to the same live process and sees the same state.
        {
            BackendClient desktopClient;
            require(desktopClient.connectTo(socketName), "Qt frontend attaches to existing headless service");
            bool desktopChanged = false;
            QObject::connect(&desktopClient, &BackendClient::eventReceived, &app,
                             [&](const QString &name, const QJsonObject &) {
                if (name == "changed") desktopChanged = true;
            });
            const QJsonObject desktopProjects = desktopClient.call("projects");
            require(desktopProjects.value("ok").toBool()
                        && desktopProjects.value("result").toArray().size() == 1
                        && desktopProjects.value("result").toArray().first().toObject().value("id") == projectId,
                    "Qt frontend sees headless service state");
            const QString tuiProjects = runTui({"--socket", socketName, "projects"});
            require(tuiProjects.contains(projectId) && tuiProjects.contains("Frontend boundary sentinel"),
                    "TUI frontend sees same headless service state");
            raw.readAll(); // Discard the earlier addProject event before the shared mutation.
            runTui({"--socket", socketName, "project", "rename", projectId, "Renamed through TUI"});
            const QJsonArray renamedProjects = desktopClient.call("projects").value("result").toArray();
            require(renamedProjects.size() == 1
                        && renamedProjects.first().toObject().value("name") == "Renamed through TUI",
                    "TUI change is immediately visible in Qt frontend");
            require(desktopChanged && awaitEvent(raw, "changed"),
                    "headless backend broadcasts change events to both connected frontends");
            require(daemon.state() == QProcess::Running,
                    "headless service survives client requests and closed stdin");
        }
        raw.disconnectFromServer();
        require(daemon.state() == QProcess::Running,
                "headless service remains available after frontend disconnects");
        daemon.kill();
        require(daemon.waitForFinished(3000), "stop headless backend");

        // One-shot CLI commands retain compatibility by starting their own backend.
        const QString localProjects = runTui({"--data", dataPath, "projects"});
        require(localProjects.contains(projectId), "one-shot TUI command starts owned backend");
        return 0;
    } catch (const std::exception &error) {
        fprintf(stderr, "frontend boundary test: %s\n", error.what());
        return 1;
    }
}
