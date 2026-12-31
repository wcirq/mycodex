#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>

namespace wb {

// A cursor over a validated, permission-filtered snapshot. The model can
// choose an existing outgoing port, never invent a node, tool or destination.
class WorkflowRun {
public:
    void reset(const QJsonObject &definition, const QJsonObject &preview);
    QJsonObject node(const QString &id) const { return nodes_.value(id); }
    QString start() const { return start_; }
    QJsonObject edge(const QString &from, const QString &port = "next") const;
    QJsonObject visit(const QString &id);
    QString decisionPrompt(const QString &id) const;
    QJsonObject parseDecision(const QString &id, const QString &text, QString *error) const;
    QJsonObject transition(const QJsonObject &visit, const QJsonObject &choice, bool forced);
    bool atLimit(const QString &id) const;
    bool endsAfter(const QString &id) const;
    QString trigger() const { return trigger_; }
    int linearAgentCount() const { return linearCount_; }
private:
    QString start_, trigger_;
    QHash<QString,QJsonObject> nodes_;
    QHash<QString,QJsonArray> edges_;
    QHash<QString,int> visits_, iterations_;
    QJsonObject rules_, sourceNames_;
    int linearCount_ = 0;
};

} // namespace wb
