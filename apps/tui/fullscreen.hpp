#pragma once

#include <rpc_client.hpp>

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#ifndef Q_OS_WIN
#include <termios.h>
#endif

class QSocketNotifier;

namespace tui {

// Interactive full-screen terminal frontend. All work still goes through RPC.
class Fullscreen final : public QObject {
    Q_OBJECT
public:
    explicit Fullscreen(RpcClient &client);
    ~Fullscreen() override;
    int run();
private:
    void refreshNavigation();
    void select(int index);
    void refreshMessages();
    void refreshActive();
    void showWorkflow(const QString &example);
    void submit();
    void key(int code, QChar character = {});
    void draw();
    void write(const QString &value);
    QString fit(const QString &value, int width) const;
    int terminalWidth() const;
    int terminalHeight() const;
    void consumeByte(char byte);

    RpcClient &client_;
    QEventLoop loop_;
    QTimer poll_;
    QTimer activeRefresh_;
    QJsonArray projects_;
    struct Entry { QString title; QString projectId; QString sessionId; bool project = false; };
    QVector<Entry> entries_;
    QVector<QString> conversation_;
    QString projectId_;
    QString sessionId_;
    QString turnId_;
    QString providerId_;
    QString input_;
    QString live_;
    QString status_;
    QJsonObject pending_;
    int selection_ = 0;
    int scroll_ = 0;
    bool navFocus_ = false;
    bool dirty_ = true;
    bool active_ = false;
    bool screenEntered_ = false;
    int calls_ = 0;
    QByteArray utf8_;
    QByteArray escape_;
#ifdef Q_OS_WIN
    void *inputHandle_ = nullptr;
    void *outputHandle_ = nullptr;
    unsigned long originalInputMode_ = 0;
    unsigned long originalOutputMode_ = 0;
#else
    int originalFlags_ = 0;
    ::termios *originalTermios_ = nullptr;
    QSocketNotifier *notifier_ = nullptr;
#endif
};

} // namespace tui
