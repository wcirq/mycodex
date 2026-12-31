#include <workbench/runtime_layout.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QVersionNumber>
#include <algorithm>

namespace wb {
namespace {

QString toolName(RuntimeLayout::Tool tool) {
    return tool == RuntimeLayout::Tool::Git ? QStringLiteral("git") : QStringLiteral("python");
}

QStringList executableNames(RuntimeLayout::Tool tool) {
#ifdef Q_OS_WIN
    return tool == RuntimeLayout::Tool::Git
        ? QStringList{QStringLiteral("cmd/git.exe"), QStringLiteral("bin/git.exe"), QStringLiteral("git.exe")}
        : QStringList{QStringLiteral("python.exe")};
#else
    return tool == RuntimeLayout::Tool::Git
        ? QStringList{QStringLiteral("bin/git"), QStringLiteral("git")}
        : QStringList{QStringLiteral("bin/python3"), QStringLiteral("bin/python"), QStringLiteral("python3")};
#endif
}

QString usableFile(const QString &path) {
    const QFileInfo info(path);
#ifdef Q_OS_WIN
    // Windows App Execution Aliases (notably python.exe/python3.exe) can be
    // executable Store launchers rather than an installed interpreter.
    if (QDir::fromNativeSeparators(info.absoluteFilePath())
            .contains(QStringLiteral("/Microsoft/WindowsApps/"), Qt::CaseInsensitive)) return {};
#endif
    return info.isAbsolute() && info.isFile() && info.isExecutable()
        ? info.canonicalFilePath() : QString();
}

bool validVersion(const QString &version) {
    static const QRegularExpression allowed(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
    return version != QStringLiteral(".") && version != QStringLiteral("..")
        && allowed.match(version).hasMatch();
}

Qt::CaseSensitivity pathCase() {
#ifdef Q_OS_WIN
    return Qt::CaseInsensitive;
#else
    return Qt::CaseSensitive;
#endif
}

} // namespace

RuntimeLayout::RuntimeLayout(QString root)
    : root_(root.isEmpty() ? defaultRoot() : QDir::cleanPath(QFileInfo(root).absoluteFilePath())) {}

QString RuntimeLayout::defaultRoot() {
    // AppDataLocation is selected for the active Qt application. Normalize its
    // application/organization suffix so CLI, daemon, and GUI use one root.
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (appData.isEmpty()) return {};
    QDir base(appData);
    const QString application = QCoreApplication::applicationName();
    if (!application.isEmpty() && base.dirName().compare(application, pathCase()) == 0) base.cdUp();
    const QString organization = QCoreApplication::organizationName();
    if (!organization.isEmpty() && base.dirName().compare(organization, pathCase()) == 0) base.cdUp();
    return QDir::cleanPath(base.filePath(QStringLiteral("MyCodex/Workbench")));
}

QString RuntimeLayout::path(Area area) const {
    if (root_.isEmpty()) return {};
    QString child;
    switch (area) {
    case Area::Config: child = QStringLiteral("config"); break;
    case Area::Data: child = QStringLiteral("data"); break;
    case Area::Cache: child = QStringLiteral("cache"); break;
    case Area::Logs: child = QStringLiteral("logs"); break;
    case Area::Tmp: child = QStringLiteral("tmp"); break;
    case Area::Tools: child = QStringLiteral("tools"); break;
    case Area::Jobs: child = QStringLiteral("jobs"); break;
    case Area::Sessions: child = QStringLiteral("sessions"); break;
    case Area::Locks: child = QStringLiteral("locks"); break;
    }
    return QDir(root_).filePath(child);
}

QString RuntimeLayout::versionsPath(Tool tool) const {
    if (root_.isEmpty()) return {};
    return QDir(path(Area::Tools)).filePath(QStringLiteral("versions/") + toolName(tool));
}

QString RuntimeLayout::versionPath(Tool tool, const QString &version) const {
    if (root_.isEmpty() || !validVersion(version)) return {};
    return QDir(versionsPath(tool)).filePath(version);
}

QStringList RuntimeLayout::installedVersions(Tool tool) const {
    QStringList versions;
    if (root_.isEmpty()) return versions;
    QSet<QString> seen;
    const QStringList roots{versionsPath(tool),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tools/versions/") + toolName(tool))};
    for (const QString &root : roots) {
        const QDir directory(root);
        for (const QFileInfo &entry : directory.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (validVersion(entry.fileName()) && isContained(directory.absolutePath(), entry.absoluteFilePath())
                && !seen.contains(entry.fileName())) {
                seen.insert(entry.fileName());
                versions.push_back(entry.fileName());
            }
        }
    }
    std::sort(versions.begin(), versions.end(), [](const QString &left, const QString &right) {
        const auto a = QVersionNumber::fromString(left);
        const auto b = QVersionNumber::fromString(right);
        const int comparison = QVersionNumber::compare(a, b);
        return comparison ? comparison > 0 : left.compare(right, Qt::CaseInsensitive) > 0;
    });
    return versions;
}

QString RuntimeLayout::findTool(Tool tool, const QString &version,
                                const QString &explicitExecutable, bool includeSystemPath) const {
    if (!explicitExecutable.isEmpty()) return usableFile(explicitExecutable);
    if (root_.isEmpty()) return {};
    if (!version.isEmpty() && !validVersion(version)) return {};
    const QStringList versions = version.isEmpty() ? installedVersions(tool) : QStringList{version};
    const QStringList roots{versionsPath(tool),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tools/versions/") + toolName(tool))};
    for (const QString &candidateVersion : versions) {
        for (const QString &root : roots) {
            const QString directory = QDir(root).filePath(candidateVersion);
            for (const QString &name : executableNames(tool)) {
                const QString candidate = QDir(directory).filePath(name);
                const QString executable = usableFile(candidate);
                if (!executable.isEmpty() && isContained(directory, executable)) return executable;
            }
        }
    }
    if (!version.isEmpty() || !includeSystemPath) return {};
    const QStringList systemNames = tool == Tool::Git
        ? QStringList{QStringLiteral("git")}
        : QStringList{QStringLiteral("python3"), QStringLiteral("python")};
    for (QString directory : qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        directory = directory.trimmed();
        if (directory.startsWith('"') && directory.endsWith('"') && directory.size() >= 2)
            directory = directory.mid(1, directory.size() - 2);
        for (QString name : systemNames) {
#ifdef Q_OS_WIN
            name += QStringLiteral(".exe");
#endif
            const QString executable = usableFile(QDir(directory).filePath(name));
            if (!executable.isEmpty()) return executable;
        }
    }
    return {};
}

bool RuntimeLayout::ensure(QString *error) const {
    if (root_.isEmpty()) {
        if (error) *error = QStringLiteral("应用数据目录不可用");
        return false;
    }
    const QStringList directories = {
        root_, path(Area::Config), path(Area::Data), path(Area::Cache),
        path(Area::Logs), path(Area::Tmp), path(Area::Tools),
        versionsPath(Tool::Git), versionsPath(Tool::Python),
        path(Area::Jobs), path(Area::Sessions), path(Area::Locks)
    };
    for (const QString &directory : directories) {
        if (!QDir().mkpath(directory)) {
            if (error) *error = QStringLiteral("无法创建目录：") + directory;
            return false;
        }
    }
    if (error) error->clear();
    return true;
}

bool RuntimeLayout::isContained(const QString &directory, const QString &candidate) {
    const QString root = QDir::fromNativeSeparators(QFileInfo(directory).canonicalFilePath());
    const QString target = QDir::fromNativeSeparators(QFileInfo(candidate).canonicalFilePath());
    if (root.isEmpty() || target.isEmpty()) return false;
    const QString cleanRoot = QDir::cleanPath(root);
    const QString prefix = cleanRoot.endsWith(QLatin1Char('/'))
        ? cleanRoot : cleanRoot + QLatin1Char('/');
    return target.compare(root, pathCase()) == 0 || target.startsWith(prefix, pathCase());
}

} // namespace wb
