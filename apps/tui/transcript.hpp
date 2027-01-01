#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace tui {
enum class Tone { Normal, Muted, Accent, Title, User, Success, Warning, Error, Code };
struct Line {
    QString text;
    Tone tone = Tone::Normal;
};

QVector<Line> chatLines(const QJsonArray &messages, const QString &live, int columns, bool expanded);
QVector<Line> approvalLines(const QJsonObject &pending, int columns);
QString approvalKeys(const QJsonObject &pending);
} // namespace tui
