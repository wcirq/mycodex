#include "fullscreen.hpp"
#include "cells.hpp"

namespace tui {

void Fullscreen::clearSelection() {
    downX_ = downY_ = -1;
    selection_ = {};
    mouseFrame_ = {};
    dirty_ = true;
}

void Fullscreen::copySelection() {
    if (!selection_.active()) return;
    const auto text = selectedText(mouseFrame_.rows,selection_,mouseFrame_.sources);
    clearSelection();
    copyMessage_ = text.isEmpty() ? QString("选区没有文字") : writeClipboard(text);
    copyHint_.start(2000);
}

void Fullscreen::mouse(const MouseEvent &event) {
    if (previous_.columns < 29 || previous_.rows.size() < 9) return;
    const int x = qBound(0,event.x,previous_.columns-1);
    const int y = qBound(0,event.y,int(previous_.rows.size())-1);
    if (event.type == Pointer::Wheel) {
        clearSelection();
        copyHint_.stop();
        wheel(x,y,event.steps);
        return;
    }
    if (event.type == Pointer::Copy) {
        copySelection();
        return;
    }
    if (event.type == Pointer::Press) {
        copyHint_.stop();
        if (selection_.active()) {
            if (y == previous_.rows.size()-1 && x < 13) copySelection();
            else clearSelection();
            return;
        }
        // Freeze the painted text, including its hit targets, throughout a
        // gesture. Streaming updates continue in View without moving a selection.
        mouseFrame_ = previous_;
        downX_ = x;
        downY_ = y;
        return;
    }
    if (downX_ < 0) return;
    if (x != downX_ || y != downY_ || selection_.active()) {
        selection_ = mouseFrame_.selectionAt(downX_,downY_);
        selection_.x2 = qBound(selection_.left,x,selection_.right);
        selection_.y2 = y;
        dirty_ = true;
    }
    if (event.type != Pointer::Release) return;
    downX_ = downY_ = -1;
    if (selection_.active()) return;
    const auto hit = mouseFrame_.hitAt(x,y);
    mouseFrame_ = {};
    dirty_ = true;
    click(hit,x);
}

void Fullscreen::wheel(int x, int y, int steps) {
    const int lines = 3*steps;
    if (x < previous_.rail && previous_.navSpace > 0) {
        const int limit = qMax(0,int(s_.navigation().size())-previous_.navSpace);
        const int start = s_.navTop < 0 ? previous_.navStart : s_.navTop;
        s_.navTop = qBound(0,start+lines,limit);
    } else if (s_.page == Page::Models) {
        s_.modelIndex = qBound(0,s_.modelIndex+lines,qMax(0,int(s_.models.size())-1));
    } else if (previous_.hitAt(x,y).action == Action::Completion) {
        s_.commandIndex = qBound(0,s_.commandIndex+steps,qMax(0,int(s_.suggestions().size())-1));
    } else {
        s_.scroll = qBound(0,s_.scroll + (previous_.fromTop ? lines : -lines),previous_.scrollLimit);
    }
}

void Fullscreen::click(const Hit &hit, int x) {
    // Resolve stable IDs again because a backend refresh may reorder lists
    // between press and release. Only explicit keyboard input can approve.
    if (hit.action == Action::Entry) {
        for (int i=0; i<s_.entries.size(); ++i) {
            if (s_.entries.at(i).key() == hit.value) { select(i); break; }
        }
        return;
    }
    if (hit.action == Action::Back) { key(27); return; }
    if (hit.action == Action::Navigation) {
        if (s_.page != Page::Chat) key(27);
        if (!s_.nav) key(11);
        return;
    }
    if (hit.action == Action::NewChat) { newSession(false); return; }
    if (s_.nav && x >= previous_.rail) key(27);
    if (hit.action == Action::Model && s_.page == Page::Models) {
        for (int i=0; i<s_.models.size(); ++i) {
            if (s_.models.at(i).id != hit.value) continue;
            s_.modelIndex = i;
            chooseModel(i);
            break;
        }
        return;
    }
    if (s_.page != Page::Chat) return;
    if (hit.action == Action::Editor && (!s_.reviewing() || s_.question())) {
        const int column = qMax(0,x-hit.x-4);
        const auto [begin,end] = cells::columnRange(hit.value,column,column);
        const auto caret = begin < end && cells::width(hit.value.left(begin)) < column ? end : begin;
        s_.cursor = qBound(0,hit.index+int(caret),int(s_.input.size()));
        return;
    }
    if (s_.reviewing()) return;
    switch (hit.action) {
    case Action::Models: showModels(); break;
    case Action::Steps:
        if (hit.index < 0) key(18);
        else if (hit.value == s_.selected().key()) s_.toggleSteps(hit.index,hit.y-2);
        break;
    case Action::Latest: s_.scroll = 0; break;
    case Action::Help: showHelp(); break;
    case Action::Commands:
        if (s_.input.isEmpty()) setInput("/");
        else if (s_.input.startsWith('/')) s_.dismissSuggestions = false;
        else showHelp();
        break;
    case Action::Completion:
        if (s_.suggestions().value(hit.index).name == hit.value) {
            s_.commandIndex = hit.index;
            key(9); // Complete only. Enter remains an explicit decision.
        }
        break;
    default: break;
    }
}

} // namespace tui
