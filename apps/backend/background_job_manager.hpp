#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QStringList>

// Owns long-running commands independently of any desktop progress window.
// Callers must authorize commands and validate the project/session relationship.
class BackgroundJobManager final : public QObject {
    Q_OBJECT
public:
    struct StartRequest {
        QString projectId;
        QString sessionId;
        QString turnId;
        QString title;
        QString projectPath;
        QString command;
        QString shell;
        QStringList toolDirectories; // Validated app-owned Git/Python bin directories.
        int timeoutMs = 60 * 60 * 1000;
    };

    explicit BackgroundJobManager(const QString &jobsDirectory, QObject *parent = nullptr);
    ~BackgroundJobManager() override;

    QString start(const StartRequest &request, QString *error = nullptr);
    QJsonArray list(const QString &sessionId = {}) const;
    QJsonObject detail(const QString &jobId) const;
    bool cancel(const QString &jobId, QString *error = nullptr);
    int runningCount() const;

signals:
    void changed(const QJsonObject &job);
    void finished(const QJsonObject &job);

private:
    struct Record {
        QJsonObject fields;
        QString logTail;
        QByteArray pendingBytes;
        QProcess *process = nullptr;
        bool cancelRequested = false;
        bool timedOut = false;
        bool notifyScheduled = false;
        qint64 lastNotifiedMs = 0;
#ifdef Q_OS_WIN
        void *processJob = nullptr;
#endif
    };

    QString jobsDirectory_;
    QHash<QString, Record> records_;

    void load();
    bool persist(const QString &jobId) const;
    void notify(const QString &jobId, bool immediate = false);
    void readOutput(const QString &jobId);
    void consumeLine(const QString &jobId, const QByteArray &bytes);
    void stopProcess(const QString &jobId);
    QJsonObject publicFields(const Record &record, bool includeLog) const;
};
