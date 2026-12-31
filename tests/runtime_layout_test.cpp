#include <workbench/runtime_layout.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace {
void check(bool ok, const char *message) {
    if (!ok) qFatal("%s", message);
}

QString installFixture(const QString &path) {
    check(QDir().mkpath(QFileInfo(path).absolutePath()), "create tool directory");
    check(QFile::copy(QCoreApplication::applicationFilePath(), path), "copy executable fixture");
    check(QFileInfo(path).isExecutable(), "fixture must be executable");
    return QFileInfo(path).canonicalFilePath();
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    check(temporary.isValid(), "temporary directory");

    const wb::RuntimeLayout layout(temporary.path() + "/owned-runtime");
    check(!QFileInfo(layout.root()).exists(), "constructor has no side effects");
    QString error;
    check(layout.ensure(&error) && error.isEmpty(), "create runtime layout");
    for (const auto area : {wb::RuntimeLayout::Area::Config, wb::RuntimeLayout::Area::Data,
                            wb::RuntimeLayout::Area::Cache, wb::RuntimeLayout::Area::Logs,
                            wb::RuntimeLayout::Area::Tmp, wb::RuntimeLayout::Area::Tools,
                            wb::RuntimeLayout::Area::Jobs, wb::RuntimeLayout::Area::Sessions,
                            wb::RuntimeLayout::Area::Locks}) {
        check(QFileInfo(layout.path(area)).isDir(), "runtime area exists");
        check(wb::RuntimeLayout::isContained(layout.root(), layout.path(area)), "area stays inside root");
    }

    check(layout.versionPath(wb::RuntimeLayout::Tool::Python, "../escape").isEmpty(),
          "reject relative traversal");
    check(layout.versionPath(wb::RuntimeLayout::Tool::Python, "3/12").isEmpty(),
          "reject slash in version");
    check(layout.versionPath(wb::RuntimeLayout::Tool::Python, "..").isEmpty(),
          "reject parent version");
    check(!wb::RuntimeLayout::isContained(layout.root(), temporary.path()),
          "parent is outside runtime root");

#ifdef Q_OS_WIN
    const QString pythonName = QStringLiteral("python.exe");
    const QString gitName = QStringLiteral("cmd/git.exe");
#else
    const QString pythonName = QStringLiteral("bin/python3");
    const QString gitName = QStringLiteral("bin/git");
#endif
    const QString pyOld = installFixture(QDir(layout.versionPath(wb::RuntimeLayout::Tool::Python, "3.9.20"))
                                             .filePath(pythonName));
    const QString pyNew = installFixture(QDir(layout.versionPath(wb::RuntimeLayout::Tool::Python, "3.12.8"))
                                             .filePath(pythonName));
    const QString git = installFixture(QDir(layout.versionPath(wb::RuntimeLayout::Tool::Git, "2.50.1"))
                                           .filePath(gitName));
    check(layout.findTool(wb::RuntimeLayout::Tool::Python, {}, {}, false) == pyNew,
          "newest bundled Python is preferred");
    check(layout.findTool(wb::RuntimeLayout::Tool::Python, "3.9.20", {}, false) == pyOld,
          "specified Python version is used");
    check(layout.findTool(wb::RuntimeLayout::Tool::Git, {}, {}, false) == git,
          "bundled Git is discovered");
    check(layout.findTool(wb::RuntimeLayout::Tool::Python, "8.0", {}, true).isEmpty(),
          "missing requested version must not fall back");

    const QString external = installFixture(temporary.path() + "/outside/explicit-python"
#ifdef Q_OS_WIN
                                            ".exe"
#endif
    );
    check(layout.findTool(wb::RuntimeLayout::Tool::Python, {}, external, false) == external,
          "explicit installed path wins");
    check(layout.findTool(wb::RuntimeLayout::Tool::Python, {}, temporary.path() + "/missing", true).isEmpty(),
          "invalid explicit path must not fall back");

#ifdef Q_OS_WIN
    const QString aliasDirectory = temporary.path() + "/Microsoft/WindowsApps";
    installFixture(aliasDirectory + "/python3.exe");
    const QString realPython = installFixture(temporary.path() + "/real-python/python.exe");
    const QByteArray originalPath = qgetenv("PATH");
    qputenv("PATH", (aliasDirectory + QDir::listSeparator()
                     + QFileInfo(realPython).absolutePath()).toLocal8Bit());
    const wb::RuntimeLayout emptyLayout(temporary.path() + "/empty-runtime");
    check(emptyLayout.findTool(wb::RuntimeLayout::Tool::Python) == realPython,
          "skip Windows Store launcher and discover a real later interpreter");
    qputenv("PATH", originalPath);
#endif

    const QString oldAppName = QCoreApplication::applicationName();
    QCoreApplication::setApplicationName(QStringLiteral("workbenchd"));
    const QString backendRoot = wb::RuntimeLayout::defaultRoot();
    QCoreApplication::setApplicationName(QStringLiteral("workbench-desktop"));
    const QString desktopRoot = wb::RuntimeLayout::defaultRoot();
    QCoreApplication::setApplicationName(oldAppName);
    check(backendRoot == desktopRoot, "all frontends and backend share default root");
    check(backendRoot.endsWith(QStringLiteral("MyCodex/Workbench")), "namespaced default root");
    return 0;
}
