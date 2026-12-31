#include "../apps/backend/background_job_manager.hpp"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <cstdlib>

namespace {
bool waitUntil(const std::function<bool()> &check, int timeoutMs = 10000) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        if (check()) return true;
        QThread::msleep(20);
    }
    return check();
}

void require(bool condition, const QString &message) {
    if (condition) return;
    fprintf(stderr, "%s\n", message.toUtf8().constData());
    std::exit(1);
}

BackgroundJobManager::StartRequest requestFor(const QString &projectPath, const QString &command) {
    BackgroundJobManager::StartRequest request;
    request.projectId = "project-1";
    request.sessionId = "session-1";
    request.turnId = "turn-1";
    request.title = QStringLiteral("测试备份进度");
    request.projectPath = projectPath;
    request.command = command;
    request.timeoutMs = 10000;
#ifdef Q_OS_WIN
    request.shell = "powershell";
#else
    request.shell = "sh";
#endif
    return request;
}
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    require(temp.isValid(), "temporary directory unavailable");
    const QString jobsDir = temp.filePath("jobs");
    const QString project = temp.filePath("project");
    require(QDir().mkpath(project), "could not create project directory");

    {
        BackgroundJobManager jobs(jobsDir);
        int updates = 0;
        auto connection = QObject::connect(&jobs, &BackgroundJobManager::changed, &app,
                                           [&updates](const QJsonObject &) { ++updates; });
#ifdef Q_OS_WIN
        const QString command = QStringLiteral(
            "Write-Output 'WB_PROGRESS:{\"percent\":25,\"stage\":\"复制\",\"detail\":\"第一段\"}'; "
            "Start-Sleep -Milliseconds 900; "
            "Write-Output 'WB_PROGRESS:{\"percent\":75,\"stage\":\"校验\"}'; "
            "Write-Output 'done'");
#else
        const QString command = QStringLiteral(
            "printf '%s\\n' 'WB_PROGRESS:{\"percent\":25,\"stage\":\"复制\",\"detail\":\"第一段\"}'; "
            "sleep 1; "
            "printf '%s\\n' 'WB_PROGRESS:{\"percent\":75,\"stage\":\"校验\"}'; "
            "printf '%s\\n' 'done'");
#endif
        QString error;
        const QString jobId = jobs.start(requestFor(project, command), &error);
        require(!jobId.isEmpty(), "start failed: " + error);
        require(waitUntil([&]() { return jobs.detail(jobId).value("percent").toDouble() >= 25; }),
                "first progress event not observed");
        const QJsonObject initial = jobs.detail(jobId);
        require(initial.value("stage").toString() == QStringLiteral("复制"), "progress stage incorrect");
        require(initial.value("projectId").toString() == "project-1", "project relationship missing");
        require(initial.value("sessionId").toString() == "session-1", "session relationship missing");
        require(initial.value("turnId").toString() == "turn-1", "turn relationship missing");
        require(!initial.contains("command"), "command leaked into job metadata");
        QObject::disconnect(connection); // Equivalent to closing the progress viewer.
        const int closedAt = updates;
        require(waitUntil([&]() { return jobs.detail(jobId).value("status").toString() == "completed"; }),
                "job did not continue after viewer closed");
        require(updates == closedAt, "closed viewer still received updates");
        const QJsonObject completed = jobs.detail(jobId);
        require(completed.value("percent").toInt() == 100, "finished progress not set to 100");
        require(completed.value("logTail").toString().contains("done"), "plain output log missing");
        require(jobs.list("session-1").size() == 1, "session-scoped list failed");
        require(jobs.list("different-session").isEmpty(), "session-scoped list leaked another job");
        require(jobs.runningCount() == 0, "completed job still counted as running");

#ifdef Q_OS_WIN
        const QString slowCommand = QStringLiteral("Start-Sleep -Seconds 20");
#else
        const QString slowCommand = QStringLiteral("sleep 20");
#endif
        const QString slowId = jobs.start(requestFor(project, slowCommand), &error);
        require(!slowId.isEmpty(), "slow job start failed: " + error);
        require(jobs.cancel(slowId, &error), "cancel failed: " + error);
        require(waitUntil([&]() { return jobs.detail(slowId).value("status").toString() == "cancelled"; }),
                "cancelled status not persisted");
    }

    {
        BackgroundJobManager reloaded(jobsDir);
        const auto records = reloaded.list("session-1");
        require(records.size() == 2, "completed/cancelled jobs did not reload");
        for (const auto &value : records)
            require(!value.toObject().contains("logTail"), "list leaked detailed output");
    }

    const QString orphanId = "orphan-job";
    QFile orphan(QDir(jobsDir).filePath(orphanId + ".json"));
    require(orphan.open(QIODevice::WriteOnly), "could not write orphan fixture");
    const QJsonObject orphanFields{{"jobId", orphanId}, {"projectId", "project-1"},
                                   {"sessionId", "session-1"}, {"turnId", "turn-1"},
                                   {"title", "old job"}, {"status", "running"},
                                   {"startedAt", "2020-01-01T00:00:00.000Z"},
                                   {"command", "never expose this"}};
    orphan.write(QJsonDocument(orphanFields).toJson(QJsonDocument::Compact));
    orphan.close();
    {
        BackgroundJobManager reloaded(jobsDir);
        require(reloaded.detail(orphanId).value("status").toString() == "interrupted",
                "orphaned active job not marked interrupted after restart");
        require(!reloaded.detail(orphanId).contains("command"), "loaded record exposed a command");
    }
    return 0;
}
