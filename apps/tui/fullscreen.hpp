#pragma once

#include "screen.hpp"
#include "mouse.hpp"
#include <rpc_client.hpp>
#include <QEventLoop>
#include <QTimer>
#ifndef Q_OS_WIN
#include <termios.h>
#endif

namespace tui {

// Interactive full-screen terminal frontend. All work still goes through RPC.
class Fullscreen final : public QObject {
    Q_OBJECT
public:
    explicit Fullscreen(RpcClient &client, const QString &modelOverride = {});
    ~Fullscreen() override;
    int run();

private:
    enum Key { Up = 1001, Down, Left, Right, Home, End, Delete, PageUp, PageDown, Help };
    struct Draft { QString text; int cursor = 0; };
    void onEvent(const QString &name, const QJsonObject &data);
    void refreshNavigation(const QString &focusKey = {});
    void select(int index);
    void refreshMessages();
    void refreshActive();
    void refreshModels();
    void setPending(const QJsonObject &pending);
    void notice(const QString &text, bool error = false);
    bool succeeded(const QJsonObject &reply);
    void showWorkflow(const QString &mode);
    void showHelp();
    void showModels();
    bool chooseModel(int index);
    bool newSession(bool withInput);
    void stop();
    void submit();
    void approve(QChar choice);
    void setInput(const QString &text, int cursor = -1);
    void insertText(const QString &text);
    void key(int code, const QString &text = {});
    void mouse(const MouseEvent &event);
    void click(const Hit &hit, int x);
    void wheel(int x, int y, int steps);
    void clearSelection();
    void copySelection();
    QString writeClipboard(const QString &text);
    void draw();
    void write(const QString &value);
    int terminalWidth() const;
    int terminalHeight() const;
    void consumeByte(char byte);

    RpcClient &client_;
    QEventLoop loop_;
    QTimer poll_, activeRefresh_, reload_;
    View s_;
    Frame previous_;
    Frame mouseFrame_;
    Selection selection_;
    QTimer copyHint_;
    QString copyMessage_;
    int downX_ = -1, downY_ = -1;
    QHash<QString, Draft> drafts_;
    QHash<QString, QString> modelChoices_;
    QString defaultProvider_, projectId_, sessionId_, turnId_;
    Draft beforeQuestion_;
    bool dirty_ = true;
    bool screenEntered_ = false;
    bool approvalVisible_ = false;
#ifdef Q_OS_WIN
    void *inputHandle_ = nullptr;
    void *outputHandle_ = nullptr;
    unsigned long originalInputMode_ = 0;
    unsigned long originalOutputMode_ = 0;
    int wheelDelta_ = 0;
#else
    QTimer escapeTimer_;
    QByteArray utf8_, escape_, paste_;
    bool pasting_ = false;
    int originalFlags_ = -1;
    ::termios *originalTermios_ = nullptr;
#endif
};

} // namespace tui
