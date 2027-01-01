#include "selection.hpp"
#include "cells.hpp"

#include <QRegularExpression>

namespace tui {
bool Selection::active() const {
    return x1 >= 0 && y1 >= 0 && x2 >= 0 && y2 >= 0 && left >= 0 && right >= left;
}

namespace {
template<class Visit>
void selectedRows(const QStringList &rows, Selection sel, Visit visit) {
    if (!sel.active()) return;
    if (sel.y1 > sel.y2 || (sel.y1 == sel.y2 && sel.x1 > sel.x2)) {
        std::swap(sel.x1, sel.x2);
        std::swap(sel.y1, sel.y2);
    }
    for (int y = sel.y1; y <= sel.y2 && y < rows.size(); ++y) {
        const int first = y == sel.y1 ? qMax(sel.left, sel.x1) : sel.left;
        const int last = y == sel.y2 ? qMin(sel.right, sel.x2) : sel.right;
        visit(y, first, last);
    }
}
} // namespace

QString selectedText(const QStringList &rows, const Selection &sel, const QHash<int,SourceRow> &sources) {
    QString result;
    selectedRows(rows, sel, [&](int y, int first, int last) {
        const auto it = sources.constFind(y);
        const bool body = it != sources.cend() && sel.right >= it->column;
        const auto line = body ? it->text : cells::clean(rows.at(y));
        const int margin = body ? it->column : 0;
        const auto [begin,end] = cells::columnRange(line,first-margin,last-margin);
        auto text = line.sliced(begin,end-begin);
        if (!body) while (text.endsWith(u' ')) text.chop(1);
        if (y > qMin(sel.y1,sel.y2) && !(body && it->continued)) result += '\n';
        result += text;
    });
    return result;
}

void highlightSelection(QStringList &rows, const Selection &sel, bool light, bool color) {
    if (!sel.active()) return;
    const QString highlight = !color ? QStringLiteral("\x1b[0;7m")
        : light ? QStringLiteral("\x1b[0;38;2;255;255;255;48;2;61;64;164m")
                : QStringLiteral("\x1b[0;38;2;22;24;32;48;2;182;177;255m");
    // Frame rows contain only the renderer's SGR escapes. Translate both text
    // offsets back into that row, restoring any styles crossed by the selection.
    static const QRegularExpression sgr(QStringLiteral("\x1b\\[[0-9;:]*m"));
    selectedRows(rows, sel, [&](int y, int first, int last) {
        const auto plain = cells::clean(rows.at(y));
        auto [begin,end] = cells::columnRange(plain,first,last);
        if (begin == end) return;
        const auto text = plain.sliced(begin,end-begin);
        auto &row = rows[y];
        QString restore = QStringLiteral("\x1b[0m");
        auto styles = sgr.globalMatch(row);
        while (styles.hasNext()) {
            const auto style = styles.next();
            if (style.capturedStart() >= end) break;
            if (style.capturedStart() <= begin) begin += style.capturedLength();
            end += style.capturedLength();
            restore += style.capturedView();
        }
        row.replace(begin, end - begin, highlight + text + restore);
    });
}
} // namespace tui
