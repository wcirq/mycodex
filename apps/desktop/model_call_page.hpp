#pragma once

#include <QStackedWidget>

class ConversationView;
class QPlainTextEdit;

// Keep the recorded source independent of the preview and of the other tabs.
class ModelCallPage final : public QStackedWidget {
public:
    enum class Kind { Document, Request, Unavailable };
    enum class Style { Auto, Literal, Note };
    struct Section {
        QString title, content;
        Style style = Style::Auto;
    };

    ModelCallPage(const QString &name, QList<Section> sections, Kind kind, QWidget *parent);
    const QString &original() const { return original_; }
    QString displayedText() const;
    bool available() const { return kind_ != Kind::Unavailable && !original_.isEmpty(); }
    bool formatted() const { return !format_.isEmpty(); }
    QString formatName() const { return format_; }
    bool beautify();
    void showOriginal();
    void appendRequest(const QString &chunk);

private:
    void renderDocument();

    Kind kind_;
    QList<Section> sections_;
    QString original_, format_;
    QPlainTextEdit *source_;
    ConversationView *preview_ = nullptr;
};
