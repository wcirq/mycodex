#include <workbench/workspace.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringConverter>

#include <functional>

namespace wb {
namespace {
bool withinRoot(const QString &rootPath, const QString &candidatePath) {
    const QString root = QDir::fromNativeSeparators(QDir::cleanPath(rootPath));
    const QString candidate = QDir::fromNativeSeparators(QDir::cleanPath(candidatePath));
#ifdef Q_OS_WIN
    return candidate.startsWith(root + '/', Qt::CaseInsensitive);
#else
    return candidate.startsWith(root + '/', Qt::CaseSensitive);
#endif
}
}

QString Workspace::resolvePath(const QString &rootPath, const QString &relativePath, bool allowNew) {
    if (relativePath.isEmpty() || QDir::isAbsolutePath(relativePath)) return {};
    const QString root = QFileInfo(rootPath).canonicalFilePath();
    if (root.isEmpty()) return {};
    const QString candidate = QDir::cleanPath(QDir(root).absoluteFilePath(relativePath));
    if (!withinRoot(root, candidate)) return {};
    QFileInfo info(candidate);
    QString real;
    if (info.exists() || info.isSymLink()) real = info.canonicalFilePath();
    else if (allowNew) {
        const QString parent = QFileInfo(info.absolutePath()).canonicalFilePath();
        if (parent.isEmpty()) return {};
        real = QDir(parent).filePath(info.fileName());
    }
    return withinRoot(root, real) ? real : QString();
}

QString Workspace::listFiles(const QString &rootPath) {
    const QString root = QFileInfo(rootPath).canonicalFilePath();
    if (root.isEmpty()) return "错误：项目目录不存在";
    QStringList files;
    const QStringList excluded = {".git", "node_modules", ".work", "build", "dist", "coverage"};
    std::function<void(const QString &, int)> walk = [&](const QString &directory, int depth) {
        if (depth > 6 || files.size() >= 250) return;
        QDir dir(directory);
        for (const auto &entry : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            if (files.size() >= 250 || excluded.contains(entry.fileName()) || entry.isSymLink()) continue;
            if (entry.isDir()) walk(entry.absoluteFilePath(), depth + 1);
            else if (entry.isFile()) files << QDir(root).relativeFilePath(entry.absoluteFilePath()).replace('\\', '/');
        }
    };
    walk(root, 0);
    return files.isEmpty() ? "（目录为空）" : files.join('\n');
}

QString Workspace::readFile(const QString &root, const QString &relativePath) {
    const QString target = resolvePath(root, relativePath);
    if (target.isEmpty()) return "错误：路径无效或超出项目";
    QFile file(target);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 120000) return "错误：文件无法读取或超过 120 KB";
    const QByteArray bytes = file.readAll();
    if (bytes.contains('\0')) return "错误：暂不支持二进制文件";
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString content = decoder(bytes);
    return decoder.hasError() ? "错误：文件不是有效 UTF-8" : content;
}

QString Workspace::searchCode(const QString &rootPath, const QString &query, const QString &glob,
                              bool regex, bool caseSensitive) {
    const QString root = QFileInfo(rootPath).canonicalFilePath();
    if (root.isEmpty()) return "错误：项目目录不存在";
    if (query.isEmpty() || query.size() > 500) return "错误：搜索词为空或过长";
    QRegularExpression pattern(regex ? query : QRegularExpression::escape(query),
                               caseSensitive ? QRegularExpression::NoPatternOption
                                             : QRegularExpression::CaseInsensitiveOption);
    if (!pattern.isValid()) return "错误：正则表达式无效：" + pattern.errorString();
    QRegularExpression filePattern;
    if (!glob.trimmed().isEmpty()) {
        filePattern = QRegularExpression(QRegularExpression::wildcardToRegularExpression(glob),
                                         QRegularExpression::CaseInsensitiveOption);
        if (!filePattern.isValid()) return "错误：文件过滤规则无效";
    }
    QStringList matches;
    const QStringList excluded = {".git", "node_modules", ".work", "build", "dist", "coverage", ".cache"};
    int scanned = 0;
    std::function<void(const QString &, int)> walk = [&](const QString &directory, int depth) {
        if (depth > 14 || scanned >= 3000 || matches.size() >= 120) return;
        QDir dir(directory);
        for (const auto &entry : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            if (scanned >= 3000 || matches.size() >= 120) break;
            if (entry.isSymLink() || excluded.contains(entry.fileName())) continue;
            if (entry.isDir()) { walk(entry.absoluteFilePath(), depth + 1); continue; }
            if (!entry.isFile() || entry.size() > 512000) continue;
            const QString relative = QDir(root).relativeFilePath(entry.absoluteFilePath()).replace('\\', '/');
            if (!glob.isEmpty() && !filePattern.match(relative).hasMatch() && !filePattern.match(entry.fileName()).hasMatch()) continue;
            ++scanned;
            QFile file(entry.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly)) continue;
            const QByteArray bytes = file.readAll();
            if (bytes.contains('\0')) continue;
            QStringDecoder decoder(QStringDecoder::Utf8);
            const QString content = decoder(bytes);
            if (decoder.hasError()) continue;
            const QStringList lines = content.split('\n');
            for (int i = 0; i < lines.size() && matches.size() < 120; ++i) {
                if (!pattern.match(lines[i]).hasMatch()) continue;
                const QString snippet = lines[i].trimmed().left(260);
                matches << QString("%1:%2: %3").arg(relative).arg(i + 1).arg(snippet);
            }
        }
    };
    walk(root, 0);
    if (matches.isEmpty()) return QString("未找到匹配内容（已扫描 %1 个文件）").arg(scanned);
    if (matches.size() >= 120 || scanned >= 3000) matches << "[结果已截断，请缩小搜索范围]";
    return matches.join('\n');
}

PatchPreview Workspace::previewPatch(const QString &original, const QJsonArray &edits) {
    if (edits.isEmpty() || edits.size() > 30) return {{}, "错误：补丁操作数须在 1 到 30 之间"};
    QString result = original;
    for (int i = 0; i < edits.size(); ++i) {
        const QJsonObject edit = edits[i].toObject();
        const QString oldText = edit.value("old_text").toString();
        const QString newText = edit.value("new_text").toString();
        if (oldText.isEmpty() || !edit.value("new_text").isString())
            return {{}, QString("错误：第 %1 项须提供非空 old_text 和 new_text").arg(i + 1)};
        const int first = result.indexOf(oldText);
        if (first < 0) return {{}, QString("错误：第 %1 项的旧内容未找到，文件可能已变化").arg(i + 1)};
        if (result.indexOf(oldText, first + oldText.size()) >= 0)
            return {{}, QString("错误：第 %1 项的旧内容出现多次，请提供更长的上下文").arg(i + 1)};
        result.replace(first, oldText.size(), newText);
        if (result.toUtf8().size() > 120000) return {{}, "错误：补丁结果超过 120 KB"};
    }
    return {result, {}};
}

QString Workspace::writeFile(const QString &target, const QByteArray &expectedHash, const QString &newContent) {
    if (newContent.toUtf8().size() > 120000) return "错误：文件超过 120 KB";
    QFile old(target);
    QByteArray current;
    if (old.exists()) {
        if (!old.open(QIODevice::ReadOnly)) return "错误：原文件无法读取";
        current = old.readAll(); old.close();
    }
    if (QCryptographicHash::hash(current, QCryptographicHash::Sha256) != expectedHash) return "错误：审批期间文件已变化，未写入，请重新读取";
    QSaveFile file(target);
    const QByteArray encoded = newContent.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(encoded) != encoded.size() || !file.commit()) return "错误：文件写入失败";
    return "已写入";
}

} // namespace wb
