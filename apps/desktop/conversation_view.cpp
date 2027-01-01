#include "conversation_view.hpp"
#include "theme.hpp"
#include "workbench_icons.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocumentFragment>
#include <QTextFrame>
#include <QTextLayout>
#include <QTextList>
#include <QTimer>

namespace {
constexpr int bubble = QTextFormat::UserProperty + 61;
constexpr int codePanel = bubble+1;
constexpr int track = bubble+2;
constexpr int alertPanel = bubble+3;
constexpr int inset = 20;

QTextCharFormat character(const QFont &base, QColor color, int size, bool strong=false) {
    auto f=base;
    f.setPixelSize(size);
    f.setWeight(strong ? QFont::DemiBold : QFont::Normal);
    QTextCharFormat fmt; fmt.setFont(f); fmt.setForeground(color);
    return fmt;
}

void appendMarkdown(QTextCursor &cursor,const QString &text,const QFont &base,bool dark) {
    QTextDocument doc;
    doc.setDefaultFont(base);
    auto features=QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub);
    features|=QTextDocument::MarkdownNoHTML;
    doc.setMarkdown(text,features);
    // A model's Markdown must never create workbench actions or fetch images.
    QVector<QPair<int,int>> images;
    for (auto b=doc.begin();b.isValid();b=b.next()) {
        auto fmt=b.blockFormat();
        const auto heading=fmt.headingLevel();
        const bool code=fmt.hasProperty(QTextFormat::BlockCodeLanguage)
                        || fmt.nonBreakableLines();
        fmt.setTopMargin(b==doc.begin() ? 0 : heading ? 18 : b.textList() ? 3 : code ? 0 : 8);
        fmt.setBottomMargin(0);
        fmt.setLineHeight(code ? 139 : 148,QTextBlockFormat::ProportionalHeight);
        if (code) {
            fmt.setNonBreakableLines(false);
            fmt.setProperty(codePanel,true);
            fmt.setLeftMargin(14); fmt.setRightMargin(14);
            const auto next=b.next().isValid() ? b.next().blockFormat() : QTextBlockFormat{};
            const bool first=!b.previous().isValid() || !b.previous().blockFormat().boolProperty(codePanel);
            const bool last=!(next.hasProperty(QTextFormat::BlockCodeLanguage) || next.nonBreakableLines());
            fmt.setTopMargin(first ? 51 : 0);
            fmt.setBottomMargin(last ? 22 : 0);
        }
        QTextCursor c(b);
        c.setBlockFormat(fmt);
        for (auto it=b.begin();!it.atEnd();++it) {
            auto f=it.fragment();
            if (!f.isValid()) continue;
            auto cf=f.charFormat();
            if (cf.isImageFormat()) {
                images.append({f.position(),f.length()});
                continue;
            }
            if (cf.isAnchor()) {
                const auto scheme=QUrl(cf.anchorHref()).scheme();
                if (scheme!="http" && scheme!="https") {
                    cf.setAnchor(false); cf.setAnchorHref({});
                    cf.setFontUnderline(false); cf.clearForeground();
                } else {
                    cf.setForeground(dark ? QColor("#abbcff") : QColor("#414fc1"));
                    cf.setFontUnderline(false);
                }
            }
            if (heading) {
                cf.clearProperty(QTextFormat::FontSizeAdjustment);
                cf.setProperty(QTextFormat::FontPixelSize,heading==1 ? 21 : heading==2 ? 18 : 16);
                cf.setFontWeight(QFont::DemiBold);
            }
            if (code || cf.fontFixedPitch()) {
                cf.setFontFamilies({"Cascadia Mono","Consolas","DejaVu Sans Mono"});
                cf.setProperty(QTextFormat::FontPixelSize,14);
                if (!code) cf.setBackground(dark ? QColor("#34343f") : QColor("#eceef7"));
            }
            if (cf==f.charFormat()) continue;
            c.setPosition(f.position()); c.setPosition(f.position()+f.length(),QTextCursor::KeepAnchor);
            c.setCharFormat(cf);
        }
    }
    for (auto it=images.crbegin();it!=images.crend();++it) {
        QTextCursor c(&doc); c.setPosition(it->first);
        c.setPosition(it->first+it->second,QTextCursor::KeepAnchor);
        const auto alt=c.charFormat().stringProperty(QTextFormat::ImageAltText);
        c.insertText(alt.isEmpty() ? "[图片]" : "["+alt+"]",QTextCharFormat{});
    }
    const auto start=cursor.position();
    cursor.insertFragment(QTextDocumentFragment(&doc));
    QTextCursor first(cursor.document()); first.setPosition(start);
    // Fragment insertion can inherit the previous line's block format.
    if (!first.currentTable() && !first.currentList()) {
        auto fmt=doc.begin().blockFormat();
        if (!fmt.boolProperty(codePanel)) fmt.setTopMargin(16);
        first.setBlockFormat(fmt);
    }
}
}

ConversationView::ConversationView(QWidget *parent, Mode mode) : QTextBrowser(parent), mode_(mode) {
    setObjectName("chatView");
    setAccessibleName("对话记录");
    setOpenLinks(false); setOpenExternalLinks(false);
    setMouseTracking(true);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setUndoRedoEnabled(false);
    document()->setDocumentMargin(inset);
    auto frameFormat=document()->rootFrame()->frameFormat();
    frameFormat.setTopMargin(37);
    document()->rootFrame()->setFrameFormat(frameFormat);
    jump_=new QPushButton(viewport());
    jump_->setObjectName("jumpToLatest");
    jump_->setFixedSize(34,34); jump_->setIconSize({18,18});
    jump_->setToolTip("回到最新消息"); jump_->setAccessibleName("回到最新消息");
    jump_->hide();
    connect(jump_,&QPushButton::clicked,this,[this] {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    });
    connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{updateJump();});
    connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{updateJump();});
}

void ConversationView::updateJump() {
    if (updating_ || mode_ == Mode::Preview) return;
    jump_->move((viewport()->width()-jump_->width())/2,viewport()->height()-jump_->height()-8);
    jump_->setVisible(verticalScrollBar()->maximum()-verticalScrollBar()->value()>55);
}

void ConversationView::measureBubble(QTextCursor &writer,const QString &text) {
    const auto width=qMax(100,viewport()->width()-inset*2);
    auto font=document()->defaultFont(); font.setPixelSize(15);
    const QFontMetrics metrics(font);
    int length=38;
    for (const auto &line:text.split('\n'))
        length=qMax(length,metrics.horizontalAdvance(line)+6);
    auto fmt=writer.blockFormat();
    fmt.setProperty(bubble,true);
    fmt.setLeftMargin(qMax(width*0.24, double(width-length-14)));
    fmt.setRightMargin(14);
    fmt.setTopMargin(31); fmt.setBottomMargin(22);
    fmt.setLineHeight(148,QTextBlockFormat::ProportionalHeight);
    writer.setBlockFormat(fmt);
}
void ConversationView::refreshBubbleWidths() {
    for (int i=0;i<rows_.size();++i) if (rows_[i].kind==ChatRow::User) {
        QTextCursor writer(document()); writer.setPosition(starts_.at(i));
        measureBubble(writer,rows_.at(i).text);
    }
}

void ConversationView::appendRow(QTextCursor &writer,const ChatRow &row) {
    const auto base=document()->defaultFont();
    const QColor ink=dark_ ? "#f0f0f3" : "#20212b";
    const QColor quiet=dark_ ? "#acadb9" : "#656777";
    const QColor accent=dark_ ? "#b6bcff" : "#5146b9";
    const QColor warning=dark_ ? "#ffc8a4" : "#953e1f";
    const auto kind=row.kind;
    if (!starts_.isEmpty()) writer.insertBlock(QTextBlockFormat{},QTextCharFormat{});
    starts_.append(writer.position());
    if (kind==ChatRow::Answer) {
        appendMarkdown(writer,row.text,base,dark_);
        return;
    }
    QString text=row.text;
    text.replace("\r\n","\n").replace('\r','\n').replace('\n',QChar::LineSeparator)
        .replace(QChar::ParagraphSeparator,QChar::LineSeparator);
    if (kind==ChatRow::User) {
        measureBubble(writer,row.text);
        writer.insertText(text,character(base,ink,15));
        return;
    }
    const bool detail=kind==ChatRow::Step || kind==ChatRow::Note;
    const bool problem=kind==ChatRow::Problem;
    const bool running=kind==ChatRow::Running;
    const auto tone=problem ? warning : running ? accent : quiet;
    QTextBlockFormat fmt;
    fmt.setTopMargin(detail ? 5 : problem ? 20 : kind==ChatRow::Summary ? 9 : 12);
    fmt.setBottomMargin(problem ? 14 : kind==ChatRow::Actions ? 14 : 0);
    fmt.setLineHeight(146,QTextBlockFormat::ProportionalHeight);
    if (detail) { fmt.setLeftMargin(24); fmt.setProperty(track,true); }
    if (problem) {fmt.setLeftMargin(14); fmt.setRightMargin(14); fmt.setProperty(alertPanel,true);}
    writer.setBlockFormat(fmt);
    if (!text.isEmpty()) writer.insertText(text,character(base,tone,problem ? 14 : 13,running));
    bool spaced=!text.isEmpty();
    for (const auto &action:row.links) {
        const auto color=action.icon=="warning" ? warning : tone;
        if (spaced) writer.insertText("     ",character(base,quiet,13));
        spaced=true;
        auto cf=character(base,color,13,running || kind==ChatRow::Changes);
        if (!action.url.isEmpty()) {
            cf.setAnchor(true); cf.setAnchorHref(action.url);
            cf.setToolTip(action.text);
        }
        if (!action.icon.isEmpty()) {
            const auto resource="chat-icon:/"+action.icon+"/"+color.name().mid(1);
            if (!document()->resource(QTextDocument::ImageResource,QUrl(resource)).isValid()) {
                document()->addResource(QTextDocument::ImageResource,QUrl(resource),
                    WorkbenchIcons::icon(action.icon,color).pixmap(36,36).toImage());
            }
            QTextImageFormat img;
            img.merge(cf); img.setName(resource); img.setWidth(15); img.setHeight(15);
            img.setVerticalAlignment(QTextCharFormat::AlignMiddle);
            writer.insertImage(img); writer.insertText(" ",cf);
        }
        writer.insertText(action.text,cf);
    }
}

void ConversationView::present(const QString &key,QVector<ChatRow> rows,bool preserve) {
    const bool dark=ThemeManager::instance().dark();
    const bool switched=key_!=key;
    if (!switched && dark==dark_ && rows==rows_) return;
    const bool reset=switched || dark!=dark_;
    const auto selected=textCursor();
    const int anchor=selected.anchor(), pos=selected.position();
    const auto selectedText=selected.selectedText();
    auto *bar=verticalScrollBar();
    const int scroll=bar->value();
    const bool follow=mode_ == Mode::Chat
        && (switched || (!preserve && !selected.hasSelection() && bar->maximum()-scroll<=35));
    key_=key; dark_=dark;
    updating_=true;
    int common=0;
    if (!reset) {
        while (common<rows.size() && common<rows_.size() && rows.at(common)==rows_.at(common)) ++common;
    }
    if (reset || !common) {
        clear(); starts_.clear();
        auto base=font(); base.setPixelSize(15); document()->setDefaultFont(base);
        auto frameFormat=document()->rootFrame()->frameFormat();
        frameFormat.setMargin(inset); frameFormat.setTopMargin(37);
        document()->rootFrame()->setFrameFormat(frameFormat);
        jump_->setIcon(WorkbenchIcons::icon("arrowDown",dark ? "#ededf2" : "#343442"));
    }
    QTextCursor writer(document());
    writer.beginEditBlock();
    writer.movePosition(QTextCursor::End);
    if (common && common<starts_.size()) {
        writer.setPosition(starts_.at(common)-1,QTextCursor::KeepAnchor);
        writer.removeSelectedText();
        starts_.resize(common);
    }
    for (int i=common;i<rows.size();++i) appendRow(writer,rows.at(i));
    writer.endEditBlock();
    rows_=std::move(rows);
    if (!switched && !selectedText.isEmpty() && qMax(anchor,pos)<document()->characterCount()) {
        QTextCursor restore(document()); restore.setPosition(anchor);
        restore.setPosition(pos,QTextCursor::KeepAnchor);
        if (restore.selectedText()==selectedText) setTextCursor(restore);
    }
    document()->documentLayout()->documentSize();
    bar->setValue(follow ? bar->maximum() : scroll);
    updating_=false;
    updateJump();
    viewport()->update();
}
void ConversationView::resizeEvent(QResizeEvent *event) {
    auto *bar=verticalScrollBar();
    const bool follow=mode_ == Mode::Chat && bar->maximum()-bar->value()<=30;
    QTextBrowser::resizeEvent(event);
    if (updating_) return;
    if (event->oldSize().width()!=event->size().width()) {
        updating_=true;
        refreshBubbleWidths();
        updating_=false;
    }
    if (follow) bar->setValue(bar->maximum());
    updateJump();
}

QRectF ConversationView::copyArea(const QTextBlock &block) const {
    const auto rect=document()->documentLayout()->blockBoundingRect(block);
    return QRectF(viewport()->width()-inset-79,rect.top()-32,72,26);
}
int ConversationView::copyTarget(const QPoint &pos) const {
    if (pos.x()<viewport()->width()-inset-80) return -1;
    const QPoint inDoc=pos+QPoint(0,verticalScrollBar()->value());
    auto b=cursorForPosition(pos+QPoint(0,27)).block();
    if (b.previous().isValid()) b=b.previous();
    for (int i=0;b.isValid() && i<3;++i,b=b.next()) {
        if (b.blockFormat().boolProperty(codePanel) && (!b.previous().isValid() || !b.previous().blockFormat().boolProperty(codePanel))
            && copyArea(b).contains(inDoc)) return b.position();
    }
    return -1;
}
void ConversationView::mousePressEvent(QMouseEvent *e) {
    copyPress_=e->button()==Qt::LeftButton ? copyTarget(e->pos()) : -1;
    if (copyPress_>=0) { e->accept(); return; }
    QTextBrowser::mousePressEvent(e);
}
void ConversationView::mouseReleaseEvent(QMouseEvent *e) {
    if (copyPress_<0) {QTextBrowser::mouseReleaseEvent(e); return;}
    const auto target=copyPress_; copyPress_=-1;
    if (target==copyTarget(e->pos()) && e->button()==Qt::LeftButton) {
        QStringList lines;
        for (auto b=document()->findBlock(target);b.isValid() && b.blockFormat().boolProperty(codePanel);b=b.next())
            lines.append(b.text());
        if (lines.isEmpty()) return;
        QApplication::clipboard()->setText(lines.join('\n').replace(QChar::LineSeparator,'\n'));
        copied_=target; viewport()->update();
        QTimer::singleShot(1500,this,[this,target]{if (copied_==target) {copied_=-1;viewport()->update();}});
    }
    e->accept();
}
void ConversationView::mouseMoveEvent(QMouseEvent *e) {
    if (!e->buttons() && copyTarget(e->pos())>=0) {
        viewport()->setCursor(Qt::PointingHandCursor); e->accept(); return;
    }
    QTextBrowser::mouseMoveEvent(e);
}

void ConversationView::paintEvent(QPaintEvent *event) {
    QPainter p(viewport());
    const int offset=verticalScrollBar()->value();
    p.translate(0,-offset);
    p.setRenderHint(QPainter::Antialiasing);
    auto *layout=document()->documentLayout();
    const QRect clip=event->rect().translated(0,offset);
    p.setPen(Qt::NoPen);
    auto b=cursorForPosition(QPoint(0,0)).block().previous();
    if (!b.isValid()) b=document()->begin();
    for (;b.isValid();b=b.next()) {
        auto rect=layout->blockBoundingRect(b);
        if (rect.top()>clip.bottom()+45 && !QTextCursor(b).currentTable()) break;
        const auto fmt=b.blockFormat();
        if (fmt.boolProperty(bubble)) {
            p.setBrush(dark_ ? QColor("#303037") : QColor("#f0f0f5"));
            rect.setLeft(inset+fmt.leftMargin()-14);
            rect.setRight(viewport()->width()-inset);
            p.drawRoundedRect(rect.adjusted(0,-10,0,10),17,17);
        } else if (fmt.boolProperty(track)) {
            p.fillRect(QRectF(inset+7,rect.top()-3,2,rect.height()+6),
                       dark_ ? QColor("#41434c") : QColor("#e1e2eb"));
        } else if (fmt.boolProperty(codePanel) || fmt.boolProperty(alertPanel)) {
            const bool alert=fmt.boolProperty(alertPanel);
            p.setBrush(alert ? (dark_ ? QColor("#402f2b") : QColor("#fff1e9"))
                             : (dark_ ? QColor("#25252d") : QColor("#f5f5f8")));
            rect.setLeft(inset); rect.setRight(viewport()->width()-inset);
            if (alert) p.drawRoundedRect(rect.adjusted(0,-8,0,8),10,10);
            else {
                const bool first=!b.previous().isValid() || !b.previous().blockFormat().boolProperty(codePanel);
                const bool last=!b.next().isValid() || !b.next().blockFormat().boolProperty(codePanel);
                auto panel=rect.adjusted(0,first?-35:-1,0,last?10:1);
                // Proportional line spacing is outside blockBoundingRect().
                // Extend the fill through it so multiline code has one background.
                if (!last) panel.setBottom(layout->blockBoundingRect(b.next()).top()+1);
                p.drawRoundedRect(panel,10,10);
                if (!first) p.drawRect(QRectF(panel.topLeft(),QSizeF(panel.width(),11)));
                if (!last) p.drawRect(QRectF(panel.bottomLeft()-QPointF(0,11),QSizeF(panel.width(),11)));
                if (first) {
                    p.save();
                    const auto color=dark_ ? QColor("#c0c0cc") : QColor("#55576b");
                    p.setPen(color);
                    auto f=p.font(); f.setPixelSize(12); p.setFont(f);
                    auto language=fmt.stringProperty(QTextFormat::BlockCodeLanguage).section(' ',0,0);
                    const auto copy=copyArea(b);
                    p.drawText(QRectF(panel.left()+14,copy.top(),panel.width()-105,26),Qt::AlignLeft|Qt::AlignVCenter,
                               language.isEmpty() ? QStringLiteral("代码") : language.left(40));
                    const bool copied=copied_==b.position();
                    WorkbenchIcons::icon(copied?"check":"copy",color).paint(&p,int(copy.left())+4,int(copy.top())+6,14,14);
                    p.drawText(copy.adjusted(23,0,0,0),Qt::AlignLeft|Qt::AlignVCenter,copied?"已复制":"复制");
                    p.restore();
                }
            }
        }
    }
    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.palette=palette(); ctx.clip=clip;
    if (textCursor().hasSelection()) {
        QAbstractTextDocumentLayout::Selection s;
        s.cursor=textCursor(); s.format.setBackground(palette().highlight());
        s.format.setForeground(palette().highlightedText()); ctx.selections.append(s);
    }
    layout->draw(&p,ctx);
}
