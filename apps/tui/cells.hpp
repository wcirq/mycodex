#pragma once

#include <QStringList>
#include <utility>

namespace tui::cells {

// Pass unstyled text here. The renderer adds trusted terminal escapes afterwards.
QString clean(const QString &text);
int width(const QString &text);
QString fit(const QString &text, int columns, bool ellipsis = false);
QStringList wrap(const QString &text, int columns);

// Inclusive screen columns -> half-open UTF-16 range in an already cleaned row.
std::pair<qsizetype, qsizetype> columnRange(const QString &plain, int first, int last);

// Positions are UTF-16 offsets in the original string, not terminal columns.
int previous(const QString &text, int utf16pos);
int next(const QString &text, int utf16pos);

} // namespace tui::cells
