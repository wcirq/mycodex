#include "model_call_page.hpp"
#include "conversation_view.hpp"
#include "theme.hpp"

#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCursor>
#include <utility>

namespace {
QString indentedJson(const QString &content, bool allowFence = false) {
    auto text = QStringView(content).trimmed();
    // Some models wrap the entire JSON answer in a Markdown code block.
    // Leave documents containing additional prose to the Markdown renderer.
    if (allowFence && (text.startsWith(u"```") || text.startsWith(u"~~~"))) {
        const auto first = text.indexOf('\n'), last = text.lastIndexOf('\n');
        if (first < 0 || first == last) return {};
        const auto language = text.sliced(3, first - 3).trimmed();
        if ((!language.isEmpty() && language.compare(u"json", Qt::CaseInsensitive) != 0)
            || text.sliced(last + 1).trimmed() != text.left(3)) return {};
        text = text.sliced(first + 1, last - first - 1).trimmed();
    }
    if (!text.startsWith('{') && !text.startsWith('[')) return {};
    const auto json = QJsonDocument::fromJson(text.toUtf8());
    return json.isNull() ? QString() : QString::fromUtf8(json.toJson(QJsonDocument::Indented));
}

QString codeBlock(const QString &language, const QString &text) {
    // A literal tool result can itself contain Markdown fences.
    QString fence = QStringLiteral("~~~");
    while (text.contains(fence)) fence += fence;
    return fence + language + '\n' + text + (text.endsWith('\n') ? QString() : "\n") + fence;
}
}

ModelCallPage::ModelCallPage(const QString &name, QList<Section> sections, Kind kind, QWidget *parent)
    : QStackedWidget(parent), kind_(kind), sections_(std::move(sections)), source_(new QPlainTextEdit(this)) {
    setContentsMargins(0,8,0,0);
    source_->setObjectName(name);
    source_->setReadOnly(true);
    source_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    source_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    if (kind_ == Kind::Request) {
        QFont font(QStringLiteral("Cascadia Code"),10);
        font.setStyleHint(QFont::Monospace);
        source_->setFont(font);
    }
    QStringList parts;
    for (const auto &section : sections_)
        parts << (section.title.isEmpty() ? section.content
                  : QStringLiteral("【%1】\n").arg(section.title) + section.content);
    original_ = parts.join("\n\n");
    if (kind_ != Kind::Document) sections_.clear();
    source_->setPlainText(original_);
    addWidget(source_);
}

void ModelCallPage::renderDocument() {
    QVector<ChatRow> rows;
    bool hasJson = false, hasMarkdown = false;
    for (const auto &section : sections_) {
        if (!section.title.isEmpty()) rows.append({ChatRow::Answer, "### " + section.title, {}});
        // Parse the payload before adding UI headings or tool output. A JSON
        // answer remains JSON even when the same call also returned tools.
        if (section.style == Style::Note) {
            rows.append({ChatRow::Note, section.content, {}});
            continue;
        }
        const auto json = indentedJson(section.content, true);
        if (!json.isEmpty()) {
            hasJson = true;
            rows.append({ChatRow::Answer, codeBlock("json", json), {}});
        } else if (section.style == Style::Literal) {
            rows.append({ChatRow::Answer, codeBlock("text", section.content), {}});
        } else {
            hasMarkdown = true;
            rows.append({ChatRow::Answer, section.content, {}});
        }
    }
    format_ = hasJson ? (hasMarkdown ? "Markdown + JSON" : "JSON") : "Markdown";
    preview_->present("model-call", std::move(rows), true);
}

bool ModelCallPage::beautify() {
    if (!available()) return false;
    if (formatted()) return true;
    if (kind_ == Kind::Request) {
        const auto json = indentedJson(original_);
        if (json.isEmpty()) return false;
        source_->setPlainText(json);
        format_ = "JSON";
        return true;
    }
    if (!preview_) {
        // Use the same read-only Markdown renderer as chat. It disables HTML,
        // external images and application action links from model content.
        preview_ = new ConversationView(this, ConversationView::Mode::Preview);
        preview_->setObjectName(source_->objectName() + "Preview");
        preview_->setAccessibleName("美化预览");
        addWidget(preview_);
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
            if (formatted()) renderDocument();
        });
    }
    setCurrentWidget(preview_);
    renderDocument();
    return true;
}

void ModelCallPage::showOriginal() {
    if (!formatted()) return;
    if (kind_ == Kind::Request) source_->setPlainText(original_);
    setCurrentWidget(source_);
    format_.clear();
}

QString ModelCallPage::displayedText() const {
    if (!formatted()) return original_;
    return preview_ ? preview_->toPlainText() : source_->toPlainText();
}

void ModelCallPage::appendRequest(const QString &chunk) {
    original_ += chunk;
    const int scroll = source_->verticalScrollBar()->value();
    QTextCursor cursor(source_->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(chunk);
    source_->verticalScrollBar()->setValue(scroll);
}
