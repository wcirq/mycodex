#pragma once
#include "theme.hpp"
#include "workbench_icons.hpp"

#include <QComboBox>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTreeWidget>

namespace chat {
inline QColor ink() { return ThemeManager::instance().dark() ? "#e9e9ef" : "#272734"; }
inline QColor muted() { return ThemeManager::instance().dark() ? "#b3b3c1" : "#626273"; }
inline QColor accent() { return ThemeManager::instance().dark() ? "#bebfff" : "#5042be"; }

// Elision uses the actual space left after the toolbar has been laid out.
class Title final : public QLabel {
public:
    explicit Title(QWidget *parent) : QLabel(parent) {
        setTextFormat(Qt::PlainText); setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setPen(ink()); p.setFont(font());
        p.drawText(contentsRect(),Qt::AlignVCenter|Qt::AlignLeft,
                   fontMetrics().elidedText(text().simplified(),Qt::ElideRight,contentsRect().width()));
    }
};

class Picker final : public QComboBox {
public:
    explicit Picker(QWidget *parent,bool model=false) : QComboBox(parent), model_(model) {
        setSizeAdjustPolicy(AdjustToMinimumContentsLengthWithIcon);
        setCursor(Qt::PointingHandCursor); setFixedHeight(34);
        setMinimumWidth(model ? 86 : 100); setMaximumWidth(model ? 245 : 174);
        setSizePolicy(model ? QSizePolicy::Expanding : QSizePolicy::Preferred,QSizePolicy::Fixed);
    }
    QSize sizeHint() const override {
        return {model_ ? 232 : fontMetrics().horizontalAdvance("本会话全部免审批")+52,34};
    }
    void showPopup() override {
        view()->setMinimumWidth(model_ ? 330 : 185);
        QComboBox::showPopup();
    }
protected:
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        const bool dark=ThemeManager::instance().dark();
        const bool elevated=!model_ && currentData().toInt()>0;
        const QColor color=!isEnabled() ? muted() : elevated ? QColor(dark?"#ffca8f":"#9c4805") : ink();
        p.setBrush(underMouse() ? QColor(dark?"#383842":"#efeff6") : QColor(Qt::transparent));
        p.setPen(hasFocus() ? QPen(accent()) : QPen(Qt::NoPen));
        p.drawRoundedRect(rect().adjusted(1,1,-1,-1),8,8);
        const QString name=currentIndex()<0 ? "选择模型" : currentText();
        const auto fm=fontMetrics();
        const int w=qMin(width(),fm.horizontalAdvance(name)+52);
        const int x=model_ ? width()-w : 0;
        WorkbenchIcons::icon(model_ ? "model" : "shield",elevated ? color : muted()).paint(&p,x+6,9,16,16);
        p.setPen(color);
        p.drawText(QRect(x+28,0,w-48,height()), Qt::AlignVCenter|Qt::AlignLeft,
                   fm.elidedText(name,Qt::ElideRight,w-48));
        WorkbenchIcons::icon("down",muted()).paint(&p,x+w-18,10,14,14);
    }
private:
    bool model_;
};

class NavigationRow final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override {
        return {145,index.parent().isValid()?36:40};
    }
    void paint(QPainter *p,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        const bool dark=ThemeManager::instance().dark();
        const bool folder=!index.parent().isValid();
        const bool current=option.state & QStyle::State_Selected;
        const bool hover=option.state & QStyle::State_MouseOver;
        const auto r=option.rect.adjusted(1,1,-1,-1);
        const auto color=current ? accent() : folder ? ink() : (dark ? QColor("#d2d2dc") : QColor("#494a58"));
        p->save(); p->setRenderHint(QPainter::Antialiasing);
        if (current || hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(current ? QColor(dark?"#343346":"#e7e6f8") : QColor(dark?"#2a2a34":"#ebecf2"));
            p->drawRoundedRect(r,9,9);
        }
        int left=r.left()+38;
        if (folder) {
            if (index.model()->hasChildren(index))
                WorkbenchIcons::icon(option.state & QStyle::State_Open ? "down" : "right",muted())
                    .paint(p,r.left()+3,r.center().y()-7,14,14);
            WorkbenchIcons::icon("folder",current?accent():muted()).paint(p,r.left()+21,r.center().y()-8,17,17);
            left+=7;
        }
        const int state=index.data(Qt::UserRole+3).toInt();
        int right=r.right()-10;
        if (state) {
            p->setPen(Qt::NoPen);
            p->setBrush(state==2 ? QColor("#e48b30") : QColor("#219b81"));
            p->drawEllipse(QPoint(right-4,r.center().y()),4,4); right-=17;
        }
        auto font=option.font; font.setPixelSize(14);
        font.setWeight(folder || current ? QFont::DemiBold : QFont::Normal);
        p->setFont(font);p->setPen(color);
        const auto label=index.data(Qt::DisplayRole).toString().simplified();
        p->drawText(QRect(left,r.top(),right-left,r.height()),Qt::AlignLeft|Qt::AlignVCenter,
                    p->fontMetrics().elidedText(label,Qt::ElideRight,right-left));
        p->restore();
    }
};

class Navigation final : public QTreeWidget {
public:
    explicit Navigation(QWidget *parent): QTreeWidget(parent) {
        setItemDelegate(new NavigationRow(this));
        setIndentation(0); setRootIsDecorated(false); setMouseTracking(true);
        setHeaderHidden(true); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    }
protected:
    void mousePressEvent(QMouseEvent *event) override {
        // A context action targets the row under the pointer, not the open chat.
        if (event->button()==Qt::RightButton) { event->accept(); return; }
        auto *target=itemAt(event->pos());
        if (event->button()==Qt::LeftButton && event->pos().x()<37 && target && !target->parent()
            && target->childCount()>0) {
            target->setExpanded(!target->isExpanded()); event->accept(); return;
        }
        QTreeWidget::mousePressEvent(event);
    }
};
} // namespace chat
