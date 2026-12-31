#include "background_job_manager.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTimer>
#include <QUuid>

#include <algorithm>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {
constexpr int maxLogCharacters = 64000;
constexpr int maxLineBytes = 8192;
constexpr int maxTimeoutMs = 24 * 60 * 60 * 1000;

QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

QString safeText(QString text, int limit) {
    text.remove(QChar::Null);
    return text.left(limit);
}

QString platformShell(const QString &requested) {
#ifdef Q_OS_WIN
    const QString shell = requested.isEmpty() ? QStringLiteral("cmd") : requested.toLower();
    if (shell != "cmd" && shell != "powershell") return {};
    const QString windows = qEnvironmentVariable("SystemRoot", "C:/Windows");
    return QDir(windows).filePath(shell == "cmd" ? "System32/cmd.exe"
                                                 : "System32/WindowsPowerShell/v1.0/powershell.exe");
#else
    if (!requested.isEmpty() && requested != "sh") return {};
    return QStringLiteral("/bin/sh");
#endif
}

QStringList shellArguments(const QString &shell, const QString &command) {
#ifdef Q_OS_WIN
    if (shell == "powershell")
        return {"-NoLogo", "-NoProfile", "-NonInteractive", "-Command",
                QStringLiteral("[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false); ") + command};
    return {"/d", "/s", "/c", command};
#else
    Q_UNUSED(shell);
    return {"-c", command};
#endif
}

QString decodeLine(const QByteArray &bytes) {
    QStringDecoder utf8(QStringConverter::Utf8);
    const QString text = utf8(bytes);
    if (!utf8.hasError()) return text;
#ifdef Q_OS_WIN
    const int count = MultiByteToWideChar(CP_OEMCP, 0, bytes.constData(), int(bytes.size()), nullptr, 0);
    if (count > 0) {
        std::wstring wide(size_t(count), L'\0');
        if (MultiByteToWideChar(CP_OEMCP, 0, bytes.constData(), int(bytes.size()), wide.data(), count))
            return QString::fromWCharArray(wide.data(), count);
    }
#endif
    return QStringLiteral("[无法解码的命令输出已隐藏]");
}
}

BackgroundJobManager::BackgroundJobManager(const QString &jobsDirectory, QObject *parent)
    : QObject(parent), jobsDirectory_(QDir(jobsDirectory).absolutePath()) {
    QDir().mkpath(jobsDirectory_);
    load();
}

BackgroundJobManager::~BackgroundJobManager() {
    for (auto it = records_.begin(); it != records_.end(); ++it) {
        if (it->process && it->process->state() != QProcess::NotRunning) {
            stopProcess(it.key());
            it->process->waitForFinished(1500);
        }
#ifdef Q_OS_WIN
        if (it->processJob) CloseHandle(static_cast<HANDLE>(it->processJob));
#endif
    }
}

void BackgroundJobManager::load() {
    const QDir dir(jobsDirectory_);
    for (const QFileInfo &entry : dir.entryInfoList({"*.json"}, QDir::Files | QDir::NoSymLinks)) {
        QFile file(entry.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 256000) continue;
        const auto doc = QJsonDocument::fromJson(file.readAll());
        if (!doc.isObject()) continue;
        const QJsonObject saved = doc.object();
        const QString id = saved.value("jobId").toString();
        if (id.isEmpty() || entry.completeBaseName() != id) continue;
        Record record;
        record.fields = saved;
        record.logTail = saved.value("logTail").toString().right(maxLogCharacters);
        record.fields.remove("logTail");
        const QString status = record.fields.value("status").toString();
        const bool orphaned = status == "running" || status == "starting";
        if (orphaned) {
            record.fields.insert("status", "interrupted");
            record.fields.insert("stage", QStringLiteral("后台服务已重启"));
            record.fields.insert("detail", QStringLiteral("原任务进程状态无法恢复，请检查目标文件后重新启动。"));
            record.fields.insert("finishedAt", nowUtc());
        }
        records_.insert(id, record);
        if (orphaned) persist(id);
    }
}

bool BackgroundJobManager::persist(const QString &jobId) const {
    const auto it = records_.constFind(jobId);
    if (it == records_.cend()) return false;
    QSaveFile file(QDir(jobsDirectory_).filePath(jobId + ".json"));
    if (!file.open(QIODevice::WriteOnly)) return false;
    QJsonObject saved = it->fields;
    saved.insert("logTail", it->logTail);
    if (file.write(QJsonDocument(saved).toJson(QJsonDocument::Compact)) < 0) return false;
    if (!file.commit()) return false;
#ifndef Q_OS_WIN
    QFile::setPermissions(file.fileName(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return true;
}

QJsonObject BackgroundJobManager::publicFields(const Record &record, bool includeLog) const {
    QJsonObject value;
    static const QStringList keys = {"jobId", "projectId", "sessionId", "turnId", "title",
                                     "status", "percent", "stage", "detail", "startedAt",
                                     "finishedAt", "exitCode"};
    for (const QString &key : keys) {
        const QJsonValue field = record.fields.value(key);
        if (!field.isUndefined()) value.insert(key, field);
    }
    if (includeLog) value.insert("logTail", record.logTail);
    return value;
}

QString BackgroundJobManager::start(const StartRequest &request, QString *error) {
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return QString();
    };
    if (request.projectId.isEmpty() || request.sessionId.isEmpty() || request.title.trimmed().isEmpty()
        || request.command.trimmed().isEmpty())
        return fail(QStringLiteral("后台任务缺少项目、会话、标题或命令"));
    const QFileInfo projectInfo(request.projectPath);
    if (!projectInfo.exists() || !projectInfo.isDir())
        return fail(QStringLiteral("项目目录不存在"));
    const QString selectedShell = request.shell.isEmpty()
#ifdef Q_OS_WIN
        ? QStringLiteral("cmd")
#else
        ? QStringLiteral("sh")
#endif
        : request.shell.toLower();
    const QString executable = platformShell(selectedShell);
    if (executable.isEmpty() || !QFileInfo::exists(executable))
        return fail(QStringLiteral("不支持的命令解释器"));
    if (request.timeoutMs < 1000 || request.timeoutMs > maxTimeoutMs)
        return fail(QStringLiteral("后台任务超时范围为 1 秒到 24 小时"));
    if (runningCount() >= 8)
        return fail(QStringLiteral("后台任务最多同时运行 8 个"));

    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    Record record;
    record.fields = {{"jobId", id}, {"projectId", request.projectId}, {"sessionId", request.sessionId},
                     {"turnId", request.turnId}, {"title", safeText(request.title.trimmed(), 160)},
                     {"status", "starting"}, {"percent", QJsonValue::Null}, {"stage", ""},
                     {"detail", ""}, {"startedAt", nowUtc()}, {"finishedAt", ""},
                     {"exitCode", QJsonValue::Null}};
    record.process = new QProcess(this);
    record.process->setWorkingDirectory(projectInfo.canonicalFilePath());
    record.process->setProcessChannelMode(QProcess::MergedChannels);
    record.process->setProgram(executable);
    record.process->setArguments(shellArguments(selectedShell, request.command));
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    QStringList toolDirectories;
    for (const QString &directory : request.toolDirectories) {
        const QFileInfo info(directory);
        if (info.isAbsolute() && info.isDir()) {
            const QString canonical = info.canonicalFilePath();
            if (!toolDirectories.contains(canonical, Qt::CaseInsensitive)) toolDirectories << canonical;
        }
    }
    if (!toolDirectories.isEmpty())
        environment.insert("PATH", toolDirectories.join(QDir::listSeparator())
                                   + QDir::listSeparator() + environment.value("PATH"));
    record.process->setProcessEnvironment(environment);
#ifndef Q_OS_WIN
    record.process->setChildProcessModifier([]() { ::setpgid(0, 0); });
#endif
    records_.insert(id, record);
    QProcess *process = record.process;
    connect(process, &QIODevice::readyRead, this, [this, id]() { readOutput(id); });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, id](int code, QProcess::ExitStatus exitStatus) {
        auto it = records_.find(id);
        if (it == records_.end()) return;
        readOutput(id);
        if (!it->pendingBytes.isEmpty()) {
            const QByteArray finalLine = it->pendingBytes;
            it->pendingBytes.clear();
            consumeLine(id, finalLine);
        }
        it = records_.find(id);
        if (it == records_.end()) return;
        const QString status = it->cancelRequested ? "cancelled"
            : it->timedOut ? "timed_out"
            : (code == 0 && exitStatus == QProcess::NormalExit ? "completed" : "failed");
        it->fields.insert("status", status);
        it->fields.insert("exitCode", code);
        it->fields.insert("finishedAt", nowUtc());
        if (status == "completed") it->fields.insert("percent", 100);
        if (it->fields.value("stage").toString().isEmpty())
            it->fields.insert("stage", status == "completed" ? QStringLiteral("已完成") : QStringLiteral("任务已结束"));
        it->process->deleteLater();
        it->process = nullptr;
#ifdef Q_OS_WIN
        if (it->processJob) { CloseHandle(static_cast<HANDLE>(it->processJob)); it->processJob = nullptr; }
#endif
        notify(id, true);
        emit finished(publicFields(*it, false));
    });
    process->start();
    if (!process->waitForStarted(3000)) {
        const QString problem = process->errorString();
        process->deleteLater();
        records_.remove(id);
        return fail(QStringLiteral("后台任务无法启动：") + problem);
    }
#ifdef Q_OS_WIN
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job && !SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                        &limits, sizeof(limits))) {
        CloseHandle(job);
        job = nullptr;
    }
    HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
                               FALSE, DWORD(process->processId()));
    const bool managed = job && child && AssignProcessToJobObject(job, child);
    if (managed) records_[id].processJob = job;
    else if (job) CloseHandle(job);
    if (child) CloseHandle(child);
    if (!managed) {
        process->blockSignals(true);
        process->kill();
        process->waitForFinished(1500);
        process->deleteLater();
        records_.remove(id);
        return fail(QStringLiteral("无法托管后台命令进程树，已停止启动"));
    }
#endif
    records_[id].fields.insert("status", "running");
    notify(id, true);
    QTimer::singleShot(request.timeoutMs, process, [this, id, process]() {
        auto it = records_.find(id);
        if (it == records_.end() || it->process != process || process->state() == QProcess::NotRunning) return;
        it->timedOut = true;
        stopProcess(id);
    });
    if (error) error->clear();
    return id;
}

void BackgroundJobManager::notify(const QString &jobId, bool immediate) {
    auto it = records_.find(jobId);
    if (it == records_.end()) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!immediate && now - it->lastNotifiedMs < 150) {
        if (!it->notifyScheduled) {
            it->notifyScheduled = true;
            QTimer::singleShot(150, this, [this, jobId]() {
                auto pending = records_.find(jobId);
                if (pending != records_.end() && pending->notifyScheduled) notify(jobId, true);
            });
        }
        return;
    }
    it->notifyScheduled = false;
    it->lastNotifiedMs = now;
    if (!persist(jobId)) {
        // The process remains observable during this backend lifetime even if
        // storage fails. Callers can inspect the job's status through detail().
    }
    emit changed(publicFields(*it, false));
}

void BackgroundJobManager::consumeLine(const QString &jobId, const QByteArray &bytes) {
    auto it = records_.find(jobId);
    if (it == records_.end()) return;
    const QString line = decodeLine(bytes).trimmed();
    if (line.isEmpty()) return;
    constexpr auto prefix = "WB_PROGRESS:";
    if (line.startsWith(QLatin1StringView(prefix))) {
        const QJsonDocument doc = QJsonDocument::fromJson(line.mid(12).toUtf8());
        if (doc.isObject()) {
            const QJsonObject progress = doc.object();
            const QJsonValue percent = progress.value("percent");
            if (percent.isDouble()) it->fields.insert("percent", qBound(0.0, percent.toDouble(), 100.0));
            if (progress.value("stage").isString())
                it->fields.insert("stage", safeText(progress.value("stage").toString(), 200));
            if (progress.value("detail").isString())
                it->fields.insert("detail", safeText(progress.value("detail").toString(), 1200));
            notify(jobId);
            return;
        }
    }
    it->logTail += safeText(line, maxLineBytes) + '\n';
    if (it->logTail.size() > maxLogCharacters) it->logTail = it->logTail.right(maxLogCharacters);
    notify(jobId);
}

void BackgroundJobManager::readOutput(const QString &jobId) {
    auto it = records_.find(jobId);
    if (it == records_.end() || !it->process) return;
    it->pendingBytes += it->process->readAll();
    while (true) {
        int boundary = it->pendingBytes.indexOf('\n');
        const int carriage = it->pendingBytes.indexOf('\r');
        if (boundary < 0 || (carriage >= 0 && carriage < boundary)) boundary = carriage;
        if (boundary < 0) break;
        const QByteArray line = it->pendingBytes.left(boundary);
        it->pendingBytes.remove(0, boundary + 1);
        consumeLine(jobId, line);
        it = records_.find(jobId);
        if (it == records_.end()) return;
    }
    if (it->pendingBytes.size() > maxLineBytes) {
        const QByteArray line = it->pendingBytes.left(maxLineBytes);
        it->pendingBytes.remove(0, maxLineBytes);
        consumeLine(jobId, line);
    }
}

void BackgroundJobManager::stopProcess(const QString &jobId) {
    auto it = records_.find(jobId);
    if (it == records_.end() || !it->process || it->process->state() == QProcess::NotRunning) return;
#ifdef Q_OS_WIN
    if (it->processJob) {
        TerminateJobObject(static_cast<HANDLE>(it->processJob), 1);
        return;
    }
    if (it->process->processId() > 0) {
        const QString taskkill = QDir(qEnvironmentVariable("SystemRoot", "C:/Windows"))
                                     .filePath("System32/taskkill.exe");
        if (QFileInfo::exists(taskkill))
            QProcess::execute(taskkill, {"/T", "/F", "/PID", QString::number(it->process->processId())});
    }
#else
    if (it->process->processId() > 0) ::kill(-pid_t(it->process->processId()), SIGKILL);
#endif
    it->process->kill();
}

bool BackgroundJobManager::cancel(const QString &jobId, QString *error) {
    auto it = records_.find(jobId);
    if (it == records_.end() || !it->process || it->process->state() == QProcess::NotRunning) {
        if (error) *error = QStringLiteral("后台任务不存在或已结束");
        return false;
    }
    it->cancelRequested = true;
    stopProcess(jobId);
    if (error) error->clear();
    return true;
}

int BackgroundJobManager::runningCount() const {
    int count = 0;
    for (auto it = records_.cbegin(); it != records_.cend(); ++it)
        if (it->process && it->process->state() != QProcess::NotRunning) ++count;
    return count;
}

QJsonArray BackgroundJobManager::list(const QString &sessionId) const {
    QList<QJsonObject> values;
    for (auto it = records_.cbegin(); it != records_.cend(); ++it)
        if (sessionId.isEmpty() || it->fields.value("sessionId").toString() == sessionId)
            values.push_back(publicFields(*it, false));
    std::sort(values.begin(), values.end(), [](const QJsonObject &a, const QJsonObject &b) {
        return a.value("startedAt").toString() > b.value("startedAt").toString();
    });
    QJsonArray result;
    for (const auto &value : values) result.append(value);
    return result;
}

QJsonObject BackgroundJobManager::detail(const QString &jobId) const {
    const auto it = records_.constFind(jobId);
    return it == records_.cend() ? QJsonObject{} : publicFields(*it, true);
}
