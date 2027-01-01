#pragma once

#include <QStringList>

namespace tui::cells {

// Pass unstyled text here. The renderer adds trusted terminal escapes afterwards.
QString clean(const QString &text);
int width(const QString &text);
QString fit(const QString &text, int columns, bool ellipsis = false);
QStringList wrap(const QString &text, int columns);

// Positions are UTF-16 offsets in the original string, not terminal columns.
int previous(const QString &text, int utf16pos);
int next(const QString &text, int utf16pos);

} // namespace tui::cells
