#include "rpc_server.hpp"

#include <QCoreApplication>
#include <QJsonDocument>

RpcServer::RpcServer(wb::Workbench &workbench, const QString &dataDirectory,
                     bool exitOnLastDisconnect, QObject *parent)
    : QObject(parent), service_(workbench, dataDirectory, this), exitOnLastDisconnect_(exitOnLastDisconnect) {
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server_, &QLocalServer::newConnection, this, &RpcServer::accept);
    connect(&service_, &RpcService::eventReady, this, &RpcServer::broadcast);
}

bool RpcServer::listen(const QString &name) { return server_.listen(name); }

void RpcServer::accept() {
    while (server_.hasPendingConnections()) {
        QLocalSocket *socket = server_.nextPendingConnection();
        hadClient_ = true;
        buffers_.insert(socket, {});
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() { consume(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket]() {
            buffers_.remove(socket);
            socket->deleteLater();
            if (exitOnLastDisconnect_ && hadClient_ && buffers_.isEmpty())
                QCoreApplication::quit();
        });
    }
}

void RpcServer::send(QLocalSocket *socket, const QJsonObject &value) {
    if (!socket || socket->state() != QLocalSocket::ConnectedState) return;
    socket->write(QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

void RpcServer::broadcast(const QJsonObject &value) {
    for (QLocalSocket *socket : buffers_.keys()) send(socket, value);
}

void RpcServer::consume(QLocalSocket *socket) {
    if (!buffers_.contains(socket)) return;
    QByteArray &buffer = buffers_[socket];
    buffer += socket->readAll();
    // Local attachment upload may contain a 20 MiB file encoded as base64.
    if (buffer.size() > 32'000'000) { socket->disconnectFromServer(); return; }
    int index;
    while (buffers_.contains(socket) && (index = buffer.indexOf('\n')) >= 0) {
        const QByteArray line = buffer.left(index);
        buffer.remove(0, index + 1);
        const QJsonDocument document = QJsonDocument::fromJson(line);
        if (document.isObject()) send(socket, service_.dispatch(document.object()));
    }
}
