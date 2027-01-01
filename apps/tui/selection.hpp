#pragma once

#include <QStringList>
#include <QHash>

namespace tui {

struct Selection {
    int x1 = -1, y1 = -1, x2 = -1, y2 = -1;
    int left = 0, right = 0; // Inclusive screen columns of the originating pane.
    bool active() const;
};

struct SourceRow {
    int column;
    QString text;
    bool continued;
};

QString selectedText(const QStringList &rows, const Selection &sel, const QHash<int,SourceRow> &sources = {});
void highlightSelection(QStringList &rows, const Selection &sel, bool light, bool color);

} // namespace tui
