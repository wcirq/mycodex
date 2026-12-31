#pragma once

#include <QString>
#include <QStringList>

namespace wb {

// Paths owned by Workbench, never by another coding assistant. Constructing the
// layout does not create anything on disk; ensure() is the explicit write step.
class RuntimeLayout final {
public:
    enum class Area { Config, Data, Cache, Logs, Tmp, Tools, Jobs, Sessions, Locks };
    enum class Tool { Git, Python };

    explicit RuntimeLayout(QString root = {});

    static QString defaultRoot();
    QString root() const { return root_; }
    QString path(Area area) const;
    QString versionsPath(Tool tool) const;
    QString versionPath(Tool tool, const QString &version) const;
    QStringList installedVersions(Tool tool) const;

    // An explicit executable must be an absolute, usable file. Supplying an
    // invalid explicit path or version fails closed instead of silently using a
    // different interpreter. With neither, bundled versions precede PATH.
    QString findTool(Tool tool, const QString &version = {},
                     const QString &explicitExecutable = {},
                     bool includeSystemPath = true) const;
    bool ensure(QString *error = nullptr) const;

    static bool isContained(const QString &directory, const QString &candidate);

private:
    QString root_;
};

} // namespace wb
