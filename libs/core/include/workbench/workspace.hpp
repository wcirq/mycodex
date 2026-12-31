#pragma once

#include <QString>
#include <QByteArray>
#include <QJsonArray>

namespace wb {

struct PatchPreview { QString content; QString error; };

class Workspace final {
public:
    static QString listFiles(const QString &root);
    static QString readFile(const QString &root, const QString &relativePath);
    static QString searchCode(const QString &root, const QString &query, const QString &glob = {}, bool regex = false, bool caseSensitive = false);
    static QString resolvePath(const QString &root, const QString &relativePath, bool allowNew = false);
    static PatchPreview previewPatch(const QString &original, const QJsonArray &edits);
    static QString writeFile(const QString &target, const QByteArray &expectedHash, const QString &newContent);
};

} // namespace wb
