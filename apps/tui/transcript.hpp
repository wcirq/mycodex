#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QVector>

namespace tui {
enum class Tone { Normal, Muted, Accent, Title, User, Success, Warning, Error, Code };
struct Line {
    QString text;
    Tone tone = Tone::Normal;
    int group = -1;
    bool continued = false; // This screen row continues a soft-wrapped logical line.
    int decoration = 0;     // UTF-16 length of a display-only prefix.
};

QVector<Line> chatLines(const QJsonArray &messages, const QString &live, int columns, bool expanded,
                        const QSet<int> &toggled = {});
QVector<Line> approvalLines(const QJsonObject &pending, int columns);
QString approvalKeys(const QJsonObject &pending);
} // namespace tui
