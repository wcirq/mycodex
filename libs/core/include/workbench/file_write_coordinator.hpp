#pragma once

#include <QHash>
#include <QObject>
#include <QString>

namespace wb {

// Coordinates pending file edits across concurrently running Workbench tasks.
// A reservation lasts from the proposed edit through approval and the atomic
// write, so a second task can ask the user before touching the same file.
class FileWriteCoordinator final : public QObject {
    Q_OBJECT
public:
    struct Owner {
        QString sessionId;
        QString turnId;
        QString itemId;
    };

    explicit FileWriteCoordinator(QObject *parent = nullptr) : QObject(parent) {}
    bool reserveFile(const QString &absolutePath, const Owner &owner, Owner *conflict = nullptr);
    void releaseFile(const QString &absolutePath, const Owner &owner);
    bool reserveCommand(const QString &projectRoot, const Owner &owner, Owner *conflict = nullptr);
    void releaseCommand(const QString &projectRoot, const Owner &owner);
    static QString pathKey(const QString &absolutePath);

signals:
    void released(const QString &pathKey);

private:
    QHash<QString, Owner> owners_;
    QHash<QString, Owner> commands_;
};

} // namespace wb
