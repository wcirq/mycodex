#include <workbench/workspace.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

namespace {
void check(bool condition, const char *message) {
    if (!condition) qFatal("%s", message);
}

void writeText(const QString &path, const QByteArray &content) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly), "open fixture");
    check(file.write(content) == content.size(), "write fixture");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    check(temp.isValid(), "temporary workspace");
    const QString root = temp.path() + "/project";
    check(QDir().mkpath(root + "/src"), "create source directory");
    writeText(root + "/src/main.cpp", "int target_value = 7;\n");
    writeText(root + "/notes.txt", "target_value is documented here\n");

    const QString all = wb::Workspace::searchCode(root, "target_value");
    check(all.contains("src/main.cpp") && all.contains("notes.txt"), "search across project files");

    const QString filtered = wb::Workspace::searchCode(root, "target_value", "*.cpp");
    check(filtered.contains("src/main.cpp") && !filtered.contains("notes.txt"), "search glob filter");

    const QJsonArray edits{QJsonObject{{"old_text", "target_value = 7"}, {"new_text", "target_value = 8"}}};
    const auto preview = wb::Workspace::previewPatch("int target_value = 7;\n", edits);
    check(preview.error.isEmpty() && preview.content == "int target_value = 8;\n", "patch preview replaces exact span");

    const auto ambiguous = wb::Workspace::previewPatch("old old", QJsonArray{QJsonObject{{"old_text", "old"}, {"new_text", "new"}}});
    check(!ambiguous.error.isEmpty(), "ambiguous patch is rejected");
    const auto missing = wb::Workspace::previewPatch("current", QJsonArray{QJsonObject{{"old_text", "stale"}, {"new_text", "new"}}});
    check(!missing.error.isEmpty(), "stale patch is rejected");
    return 0;
}
