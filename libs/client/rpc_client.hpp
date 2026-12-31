#pragma once

#include <QHash>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QProcess>

// Shared local transport for terminal, desktop and future frontend adapters.
// The wire contract is newline-delimited JSON with request IDs and events.
// This class owns a daemon only when startOwned() is used. connectTo() never
// changes the lifetime of an already running backend.
class RpcClient : public QObject {
    Q_OBJECT
public:
    explicit RpcClient(QObject *parent = nullptr);
    ~RpcClient() override;

    bool startOwned(const QString &dataDirectory = {});
    bool connectTo(const QString &socketName);
    QJsonObject call(const QString &method, const QJsonObject &params = {});
    QString lastError() const { return error_; }
    bool isConnected() const { return socket_.state() == QLocalSocket::ConnectedState; }
    QString socketName() const { return socket_.serverName(); }

signals:
    void eventReceived(const QString &name, const QJsonObject &data);

private:
    void consume();
    void disconnectCurrent();

    QProcess process_;
    QLocalSocket socket_;
    QByteArray buffer_;
    QHash<qint64, QJsonObject> responses_;
    qint64 nextId_ = 1;
    QString error_;
    bool owned_ = false;
};
