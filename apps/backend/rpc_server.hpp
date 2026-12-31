#pragma once

#include "rpc_service.hpp"

#include <QHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>

// Local IPC framing only. Business dispatch and event mapping live in RpcService,
// which another trusted transport adapter can reuse without terminal code.
class RpcServer final : public QObject {
    Q_OBJECT
public:
    explicit RpcServer(wb::Workbench &workbench, const QString &dataDirectory,
                       bool exitOnLastDisconnect = false,
                       QObject *parent = nullptr);
    bool listen(const QString &name);
    QString errorString() const { return server_.errorString(); }
private:
    void accept();
    void consume(QLocalSocket *socket);
    void send(QLocalSocket *socket, const QJsonObject &value);
    void broadcast(const QJsonObject &value);

    RpcService service_;
    QLocalServer server_;
    QHash<QLocalSocket *, QByteArray> buffers_;
    bool exitOnLastDisconnect_ = false;
    bool hadClient_ = false;
};
