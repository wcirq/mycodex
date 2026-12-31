#pragma once

#include <workbench/workbench.hpp>
#include <workbench/file_write_coordinator.hpp>
#include "background_job_manager.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>

// The application protocol has no dependency on QLocalSocket or terminal IO.
// Future web adapters can call dispatch() and subscribe to eventReady(), after
// supplying their own authenticated transport and origin/session policy.
class RpcService final : public QObject {
    Q_OBJECT
public:
    explicit RpcService(wb::Workbench &workbench, const QString &dataDirectory,
                        QObject *parent = nullptr);
    ~RpcService() override;
    QJsonObject dispatch(const QJsonObject &request);
signals:
    void eventReady(const QJsonObject &event);
private:
    void event(const QString &name, const QJsonObject &data = {});
    wb::Workbench *createWorker(QString &error);
    void attachWorker(wb::Workbench *worker);
    void disposeWorker(wb::Workbench *worker);
    wb::Workbench *workerFor(const QJsonObject &params, QString &error) const;
    QJsonObject activeState(wb::Workbench *worker, bool includePending = true) const;
    QJsonArray activeTaskList() const;
    bool hasActiveProject(const QString &projectId) const;
    wb::Workbench &workbench_;
    QString dataDirectory_;
    wb::FileWriteCoordinator writeCoordinator_;
    struct JobLease {
        QString projectPath;
        wb::FileWriteCoordinator::Owner owner;
    };
    QHash<QString, JobLease> jobLeases_;
    BackgroundJobManager jobs_;
    QSet<wb::Workbench *> workers_;
    QHash<QString, wb::Workbench *> workersBySession_;
    QHash<QString, wb::Workbench *> workersByTurn_;
    QHash<QString, QString> temporaryKeys_;
};
