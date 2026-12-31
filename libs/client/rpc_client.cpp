#include "rpc_client.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QThread>
#include <QUuid>

RpcClient::RpcClient(QObject *parent) : QObject(parent) {
    connect(&socket_, &QLocalSocket::readyRead, this, &RpcClient::consume);
}

RpcClient::~RpcClient() { disconnectCurrent(); }

void RpcClient::disconnectCurrent() {
    socket_.disconnectFromServer();
    if (socket_.state() != QLocalSocket::UnconnectedState) socket_.waitForDisconnected(300);
    buffer_.clear();
    responses_.clear();
    if (owned_ && process_.state() != QProcess::NotRunning) {
        process_.terminate();
        if (!process_.waitForFinished(1500)) {
            process_.kill();
            process_.waitForFinished(1500);
        }
    }
    owned_ = false;
}

bool RpcClient::connectTo(const QString &socketName) {
    disconnectCurrent();
    if (socketName.isEmpty()) { error_ = QStringLiteral("缺少本机服务端名称"); return false; }
    socket_.connectToServer(socketName);
    if (!socket_.waitForConnected(5000)) {
        error_ = QStringLiteral("无法连接本机后端：") + socket_.errorString();
        return false;
    }
    error_.clear();
    return true;
}

bool RpcClient::startOwned(const QString &dataDirectory) {
    disconnectCurrent();
    const QString executable = QCoreApplication::applicationDirPath() + QStringLiteral("/workbenchd")
#ifdef Q_OS_WIN
        + QStringLiteral(".exe")
#endif
        ;
    if (!QFileInfo::exists(executable)) {
        error_ = QStringLiteral("找不到后端程序：") + executable;
        return false;
    }
    const QString socketName = QStringLiteral("workbench-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    process_.setProgram(executable);
    QStringList arguments{QStringLiteral("serve"), QStringLiteral("--socket"), socketName,
                          QStringLiteral("--exit-on-disconnect")};
    if (!dataDirectory.isEmpty()) arguments += {QStringLiteral("--data"), dataDirectory};
    process_.setArguments(arguments);
    process_.start();
    if (!process_.waitForStarted(5000)) {
        error_ = process_.errorString();
        return false;
    }
    owned_ = true;
    QElapsedTimer timer; timer.start();
    while (timer.elapsed() < 5000) {
        socket_.connectToServer(socketName);
        if (socket_.waitForConnected(300)) {
            error_.clear();
            return true;
        }
        socket_.abort();
        if (process_.state() == QProcess::NotRunning) break;
        QThread::msleep(100);
    }
    // QLocalSocket can report "Invalid name" while the backend is still
    // starting or has already exited. The child process explains the failure.
    if (process_.state() != QProcess::NotRunning) process_.waitForFinished(1000);
    const QString backendError = QString::fromUtf8(process_.readAllStandardError()).trimmed();
    if (backendError.contains(QStringLiteral("数据目录已被另一个后端占用")))
        error_ = QStringLiteral("数据目录正被另一个工作台后端使用。请退出占用它的桌面端或 TUI，然后点击重试。\n") + backendError;
    else if (!backendError.isEmpty())
        error_ = QStringLiteral("后端启动失败：") + backendError;
    else
        error_ = QStringLiteral("后端未能建立本机连接：") + socket_.errorString();
    disconnectCurrent();
    return false;
}

void RpcClient::consume() {
    buffer_ += socket_.readAll();
    if (buffer_.size() > 32'000'000) {
        error_ = QStringLiteral("后端消息超过大小限制");
        socket_.abort();
        return;
    }
    int index = -1;
    while ((index = buffer_.indexOf('\n')) >= 0) {
        const QByteArray line = buffer_.left(index);
        buffer_.remove(0, index + 1);
        const QJsonDocument document = QJsonDocument::fromJson(line);
        if (!document.isObject()) continue;
        const QJsonObject value = document.object();
        if (value.contains(QStringLiteral("event")))
            emit eventReceived(value.value(QStringLiteral("event")).toString(), value);
        else if (value.contains(QStringLiteral("id")))
            responses_.insert(value.value(QStringLiteral("id")).toInteger(), value);
    }
}

QJsonObject RpcClient::call(const QString &method, const QJsonObject &params) {
    if (!isConnected()) {
        error_ = QStringLiteral("后端连接已断开");
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error_}};
    }
    const qint64 id = nextId_++;
    socket_.write(QJsonDocument(QJsonObject{{QStringLiteral("id"), id},
                                      {QStringLiteral("method"), method},
                                      {QStringLiteral("params"), params}}).toJson(QJsonDocument::Compact) + '\n');
    socket_.flush();
    QElapsedTimer timer; timer.start();
    while (!responses_.contains(id) && timer.elapsed() < 10000) {
        if (!socket_.waitForReadyRead(500) && !isConnected()) break;
        consume();
    }
    if (!responses_.contains(id)) {
        error_ = QStringLiteral("后端响应超时或连接中断");
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error_}};
    }
    const QJsonObject response = responses_.take(id);
    if (!response.value(QStringLiteral("ok")).toBool()) error_ = response.value(QStringLiteral("error")).toString();
    else error_.clear();
    return response;
}
