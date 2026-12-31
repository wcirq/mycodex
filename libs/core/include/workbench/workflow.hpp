#pragma once

#include <workbench/types.hpp>

#include <QJsonObject>
#include <QVector>

namespace wb {

// The node order is shared by all branches. Each matching branch can narrow
// the set of agents and tools without granting additional permissions.
QJsonObject defaultWorkflow();
QJsonObject specialistWorkflow(const QJsonObject &capabilities);
QJsonObject defaultExecutionFlow();
const QStringList &builtinCapabilityIds();
bool validateWorkflowRules(const QJsonObject &rules, QString *error);
bool validateWorkflow(const QJsonObject &definition, const QVector<Provider> &providers,
                      QString *error = nullptr);
QVector<QJsonObject> orderedAgentNodes(const QJsonObject &definition);
struct ResolvedWorkflow {
    QJsonObject preview;
    QJsonObject definition;
    QString prompt;
};
// Resolve a validated workflow without IO. Both preview and start use this
// function, including when the route is selected by a scheduled task.
ResolvedWorkflow resolveWorkflow(const QJsonObject &definition, const QJsonObject &capabilities,
                                 const QString &prompt, const QString &trigger,
                                 const QString &inspectRouteId = {});

} // namespace wb
