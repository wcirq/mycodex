#include "cells.hpp"

#include <QTextBoundaryFinder>

namespace tui::cells {
namespace {

// Skip both 7-bit ESC sequences and their 8-bit C1 equivalents. Incomplete
// control strings must not hide any following lines of a command or approval.
qsizetype skipEscape(QStringView text, qsizetype start) {
    auto i = start + 1;
    auto kind = text[start].unicode();
    if (kind == 0x1b) {
        if (i == text.size()) return i;
        const auto ch = text[i].unicode();
        if (ch >= 0x40 && ch <= 0x5f) {
            kind = ch + 0x40;
            ++i;
        } else {
            while (i < text.size() && text[i] >= u' ' && text[i] <= u'/') ++i;
            if (i < text.size() && text[i] >= u'0' && text[i] <= u'~') ++i;
            return i;
        }
    }
    if (kind == 0x9b) { // CSI, e.g. color or cursor motion
        while (i < text.size() && text[i] >= u' ' && text[i] <= u'?') ++i;
        if (i < text.size() && text[i] >= u'@' && text[i] <= u'~') ++i;
    } else if (kind == 0x90 || kind == 0x98 || kind == 0x9d || kind == 0x9e || kind == 0x9f) {
        while (i < text.size() && text[i] != u'\n' && text[i] != u'\r') {
            const auto ch = text[i++].unicode();
            if (ch == 7 || ch == 0x9c) break;
            if (ch == 0x1b && i < text.size() && text[i] == u'\\') { ++i; break; }
        }
    }
    return i;
}

// Terminal convention: East Asian wide/fullwidth characters and emoji use
// two cells. Ambiguous characters (box drawing, arrows, middle dot) use one.
bool wide(char32_t c) {
    if (c < 0x1100) return false;
    if (c >= 0x2e80) {
        return (c <= 0xa4cf && c != 0x303f)
            || (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff)
            || (c >= 0xfe10 && c <= 0xfe19) || (c >= 0xfe30 && c <= 0xfe6b)
            || (c >= 0xff01 && c <= 0xff60) || (c >= 0xffe0 && c <= 0xffe6)
            || (c >= 0x16fe0 && c <= 0x18dff) || (c >= 0x1aff0 && c <= 0x1b2ff)
            || c == 0x1f004 || c == 0x1f0cf || c == 0x1f18e
            || (c >= 0x1f191 && c <= 0x1f19a) || (c >= 0x1f1e6 && c <= 0x1faff)
            || (c >= 0x20000 && c <= 0x3fffd);
    }
    return c <= 0x115f || c == 0x231a || c == 0x231b || c == 0x2329 || c == 0x232a
        || (c >= 0x23e9 && c <= 0x23ec) || c == 0x23f0 || c == 0x23f3
        || c == 0x25fd || c == 0x25fe || c == 0x2614 || c == 0x2615
        || (c >= 0x2648 && c <= 0x2653) || c == 0x267f || c == 0x2693
        || c == 0x26a1 || c == 0x26aa || c == 0x26ab || c == 0x26bd || c == 0x26be
        || c == 0x26c4 || c == 0x26c5 || c == 0x26ce || c == 0x26d4 || c == 0x26ea
        || c == 0x26f2 || c == 0x26f3 || c == 0x26f5 || c == 0x26fa || c == 0x26fd
        || c == 0x2705 || c == 0x270a || c == 0x270b || c == 0x2728 || c == 0x274c
        || c == 0x274e || (c >= 0x2753 && c <= 0x2755) || c == 0x2757
        || (c >= 0x2795 && c <= 0x2797) || c == 0x27b0 || c == 0x27bf
        || c == 0x2b1b || c == 0x2b1c || c == 0x2b50 || c == 0x2b55;
}

int clusterWidth(QStringView cluster) {
    // A flag pair, emoji ZWJ sequence or base plus combining marks stays
    // together on one row, regardless of the number of UTF-16 code units.
    int columns = 0;
    for (qsizetype i = 0; i < cluster.size(); ++i) {
        char32_t c = cluster[i].unicode();
        if (QChar::isHighSurrogate(c)) c = QChar::surrogateToUcs4(char16_t(c), cluster[++i].unicode());
        if (c == 0xfe0f || c == 0x20e3) return columns ? 2 : 0;
        if (c >= 0xad && (QChar::isMark(c) || QChar::category(c) == QChar::Other_Format)) continue;
        if (wide(c)) return 2;
        columns = 1;
    }
    return columns;
}

// Adjacent ordinary Latin/Han characters always have a grapheme break.
// Shortcut repeated cursor movement over long, mostly simple drafts.
bool simple(QChar c) {
    const auto u = c.unicode();
    return (u >= 0x20 && u <= 0x7e) || (u >= 0x4e00 && u <= 0x9fff)
        || (u >= 0xff01 && u <= 0xff60);
}

// Build the boundary table once per string, not once per character. The
// short buffer avoids heap allocations for common labels and terminal rows.
template<typename Visit>
void scan(const QString &text, Visit visit) {
    if (text.isEmpty()) return;
    unsigned char buffer[256];
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text.constData(), text.size(),
                               buffer, sizeof(buffer));
    for (qsizetype start = 0; start < text.size();) {
        const auto end = finder.toNextBoundary();
        if (end <= start) break;
        const auto cluster = QStringView(text).sliced(start, end - start);
        if (!visit(cluster, cluster.front() == u'\n' ? -1 : clusterWidth(cluster))) break;
        start = end;
    }
}

} // namespace

QString clean(const QString &text) {
    const QStringView source(text);
    QString result;
    qsizetype run = 0;
    for (qsizetype i = 0; i < source.size();) {
        const auto start = i;
        const auto c = source[i++];
        if (c.isHighSurrogate() && i < source.size() && source[i].isLowSurrogate()) {
            ++i;
            continue;
        }
        const auto u = c.unicode();
        if (u == '\n' || (u >= 0x20 && (u < 0x7f || u > 0x9f) && !c.isSurrogate()
            && u != 0x061c && u != 0x200e && u != 0x200f && u != 0xfeff
            && !(u >= 0x2028 && u <= 0x202e) && !(u >= 0x2066 && u <= 0x2069))) continue;

        if (!run) result.reserve(text.size());
        result += source.sliced(run, start - run);
        if (u == '\r' || u == 0x2028 || u == 0x2029) {
            if (u == '\r' && i < source.size() && source[i] == u'\n') ++i;
            result += u'\n';
        } else if (u == '\t') result += QStringLiteral("    ");
        else if (c.isSurrogate()) result += QChar::ReplacementCharacter;
        else if (u == 0x1b || (u >= 0x80 && u <= 0x9f)) i = skipEscape(source, start);
        run = i;
    }
    if (!run) return text;
    result += source.sliced(run);
    return result;
}

int width(const QString &text) {
    int used = 0;
    scan(clean(text), [&](QStringView, int span) {
        if (span < 0) return false;
        used += span;
        return true;
    });
    return used;
}

QString fit(const QString &text, int columns, bool ellipsis) {
    if (columns <= 0) return {};
    QString result;
    result.reserve(columns);
    int used = 0, lastSpan = 0;
    qsizetype lastStart = 0;
    scan(clean(text), [&](QStringView cluster, int span) {
        if (span < 0 || used + span > columns) {
            if (ellipsis) {
                if (used == columns) {
                    result.truncate(lastStart);
                    used -= lastSpan;
                }
                result += u'…';
                ++used;
            }
            return false;
        }
        if (span) {
            lastStart = result.size();
            lastSpan = span;
        }
        result += cluster;
        used += span;
        return true;
    });
    result += QString(columns - used, u' ');
    return result;
}

QStringList wrap(const QString &text, int columns) {
    QStringList lines{QString()};
    if (columns <= 0) return lines;
    int used = 0;
    scan(clean(text), [&](QStringView cluster, int span) {
        if (span < 0 || (used && used + span > columns)) {
            lines.append(QString());
            used = 0;
        }
        if (span > columns) { // A double-width grapheme cannot fit in a single cell.
            lines.last() += QChar::ReplacementCharacter;
            used = 1;
        } else if (span >= 0) {
            lines.last() += cluster;
            used += span;
        }
        return true;
    });
    return lines;
}

std::pair<qsizetype, qsizetype> columnRange(const QString &plain, int first, int last) {
    if (last < first) return {};
    int column = 0;
    qsizetype begin = 0, end = 0;
    scan(plain, [&](QStringView cluster, int span) {
        if (span < 0 || column > last) return false;
        column += span;
        end += cluster.size();
        if (column <= first) begin = end;
        return true;
    });
    return {begin, end};
}

int previous(const QString &text, int utf16pos) {
    if (utf16pos <= 0 || text.isEmpty()) return 0;
    const int pos = int(qMin<qsizetype>(text.size(), utf16pos));
    if (pos == 1 || (simple(text[pos - 1]) && simple(text[pos - 2]))) return pos - 1;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(pos);
    return int(qMax<qsizetype>(0, finder.toPreviousBoundary()));
}

int next(const QString &text, int utf16pos) {
    const int pos = qMax(0, utf16pos);
    if (pos >= text.size() - 1) return int(text.size());
    if (simple(text[pos]) && simple(text[pos + 1])) return pos + 1;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(pos);
    const auto result = finder.toNextBoundary();
    return result < 0 ? int(text.size()) : int(result);
}

} // namespace tui::cells
