#pragma once

#include <QTextBrowser>
#include <QVector>

class QPushButton;

struct ChatLink {
    QString text, url, icon;
    bool operator==(const ChatLink &) const = default;
};

struct ChatRow {
    enum Kind { User, Answer, Summary, Running, Step, Note, Problem, Actions, Job, Changes };
    Kind kind;
    QString text;
    QList<ChatLink> links;
    bool operator==(const ChatRow &) const = default;
};

// A single native text surface keeps selection, keyboard and accessibility
// across messages. Only the changed suffix is laid out during streaming.
class ConversationView final : public QTextBrowser {
public:
    enum class Mode { Chat, Preview };
    explicit ConversationView(QWidget *parent, Mode mode = Mode::Chat);
    void present(const QString &key, QVector<ChatRow> rows, bool preserve);
protected:
    QVariant loadResource(int, const QUrl &) override { return {}; }
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
private:
    int copyTarget(const QPoint &pos) const;
    QRectF copyArea(const QTextBlock &block) const;
    int copyPress_=-1, copied_=-1;
    void appendRow(QTextCursor &writer, const ChatRow &row);
    void updateJump();
    void measureBubble(QTextCursor &writer, const QString &text);
    void refreshBubbleWidths();

    QVector<ChatRow> rows_;
    const Mode mode_;
    QVector<int> starts_;
    QString key_;
    bool dark_=false;
    bool updating_=false;
    QPushButton *jump_;
};
