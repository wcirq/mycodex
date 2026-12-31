#include <workbench/file_write_coordinator.hpp>

#include <QDir>

namespace wb {
namespace {
bool within(const QString &root, const QString &path) {
    return path == root || path.startsWith(root + '/');
}
}

QString FileWriteCoordinator::pathKey(const QString &absolutePath) {
    QString key = QDir::fromNativeSeparators(QDir::cleanPath(absolutePath));
#ifdef Q_OS_WIN
    key = key.toCaseFolded();
#endif
    return key;
}

bool FileWriteCoordinator::reserveFile(const QString &absolutePath, const Owner &owner, Owner *conflict) {
    if (absolutePath.isEmpty() || !QDir::isAbsolutePath(absolutePath)) return false;
    const QString key = pathKey(absolutePath);
    if (key.isEmpty() || owner.turnId.isEmpty() || owner.itemId.isEmpty()) return false;
    for (auto command = commands_.cbegin(); command != commands_.cend(); ++command) {
        if (!within(command.key(), key)) continue;
        if (conflict) *conflict = command.value();
        return false;
    }
    const auto found = owners_.constFind(key);
    if (found != owners_.cend()) {
        if (found->turnId == owner.turnId && found->itemId == owner.itemId) return true;
        if (conflict) *conflict = *found;
        return false;
    }
    owners_.insert(key, owner);
    return true;
}

void FileWriteCoordinator::releaseFile(const QString &absolutePath, const Owner &owner) {
    const QString key = pathKey(absolutePath);
    const auto found = owners_.constFind(key);
    if (found == owners_.cend() || found->turnId != owner.turnId || found->itemId != owner.itemId) return;
    owners_.remove(key);
    emit released(key);
}

bool FileWriteCoordinator::reserveCommand(const QString &projectRoot, const Owner &owner, Owner *conflict) {
    if (projectRoot.isEmpty() || !QDir::isAbsolutePath(projectRoot)
        || owner.turnId.isEmpty() || owner.itemId.isEmpty()) return false;
    const QString key = pathKey(projectRoot);
    for (auto file = owners_.cbegin(); file != owners_.cend(); ++file) {
        if (!within(key, file.key())) continue;
        if (conflict) *conflict = file.value();
        return false;
    }
    for (auto command = commands_.cbegin(); command != commands_.cend(); ++command) {
        if (!within(key, command.key()) && !within(command.key(), key)) continue;
        if (command->turnId == owner.turnId && command->itemId == owner.itemId) return true;
        if (conflict) *conflict = command.value();
        return false;
    }
    commands_.insert(key, owner);
    return true;
}

void FileWriteCoordinator::releaseCommand(const QString &projectRoot, const Owner &owner) {
    const QString key = pathKey(projectRoot);
    const auto found = commands_.constFind(key);
    if (found == commands_.cend() || found->turnId != owner.turnId || found->itemId != owner.itemId) return;
    commands_.remove(key);
    emit released(key);
}

} // namespace wb
