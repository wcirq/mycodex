#include "rpc_server.hpp"

#include <workbench/workbench.hpp>
#include <workbench/runtime_layout.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QStandardPaths>
#include <QTextStream>

namespace {
QString takeOption(QStringList &arguments, const QString &option) {
    const int index = arguments.indexOf(option);
    if (index < 0) return {};
    if (index + 1 >= arguments.size()) return {};
    const QString value = arguments.at(index + 1);
    arguments.removeAt(index + 1);
    arguments.removeAt(index);
    return value;
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("Workbench");
    // Preserve the existing default data directory used by the old CLI backend.
    QCoreApplication::setApplicationName("Workbench");
    QTextStream error(stderr);
    QStringList args = app.arguments().mid(1);
    if (args.contains("--help") || args.contains("help")) {
        error << "workbenchd serve --socket NAME [--data DIRECTORY] [--exit-on-disconnect]\n";
        return 0;
    }
    if (!args.isEmpty() && args.first() == "serve") args.removeFirst();
    const QString socketName = takeOption(args, "--socket");
    const QString requestedDirectory = takeOption(args, "--data");
    const bool exitOnDisconnect = args.removeAll("--exit-on-disconnect") > 0;
    if (socketName.isEmpty() || !args.isEmpty()) {
        error << "用法: workbenchd serve --socket NAME [--data DIRECTORY] [--exit-on-disconnect]\n";
        return 2;
    }

    const QString legacyDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString dataDirectory = !requestedDirectory.isEmpty() ? QDir(requestedDirectory).absolutePath()
        : QFileInfo::exists(QDir(legacyDirectory).filePath("workbench.sqlite")) ? legacyDirectory
        : wb::RuntimeLayout::defaultRoot();
    if (dataDirectory.isEmpty() || !QDir().mkpath(dataDirectory)) {
        error << "无法创建数据目录: " << dataDirectory << '\n';
        return 1;
    }
    // Existing installations continue to use their original SQLite folder.
    // New installations use the namespaced runtime root. Both receive the
    // same app-owned subdirectories without touching another assistant's data.
    wb::RuntimeLayout runtime(dataDirectory);
    QString layoutError;
    if (!runtime.ensure(&layoutError)) {
        error << "无法初始化运行目录: " << layoutError << '\n';
        return 1;
    }
    // One Workbench owns this SQLite database. Other frontends attach to its
    // socket instead of opening a second backend against the same data folder.
    QLockFile dataLock(QDir(dataDirectory).filePath(".workbenchd.lock"));
    dataLock.setStaleLockTime(0);
    if (!dataLock.tryLock(0)) {
        error << "数据目录已被另一个后端占用；请连接现有 workbenchd 的 socket: "
              << dataDirectory << '\n';
        return 1;
    }
    wb::Workbench workbench;
    if (!workbench.open(dataDirectory)) {
        error << "数据目录错误: " << workbench.lastError() << '\n';
        return 1;
    }
    RpcServer server(workbench, dataDirectory, exitOnDisconnect);
    if (!server.listen(socketName)) {
        error << "无法监听本机 socket: " << server.errorString() << '\n';
        return 1;
    }
    return app.exec();
}
