#pragma once

#include <workbench/types.hpp>

#include <QJsonObject>
#include <QVector>

namespace wb {

// Version 2 stores explicit, executable edges. The legacy loader is pure:
// viewing a saved workflow does not write a migration or change its revision.
QJsonObject upgradeWorkflow(const QJsonObject &definition, QString *error = nullptr);
QJsonObject defaultWorkflow();
QJsonObject directWorkflow();
QJsonObject specialistWorkflow(const QJsonObject &capabilities);
QJsonObject teamWorkflow();
QJsonObject loopWorkflow();
QJsonObject defaultExecutionFlow();
const QStringList &builtinCapabilityIds();
bool validateWorkflowRules(const QJsonObject &rules, QString *error);
bool validateWorkflow(const QJsonObject &definition, const QVector<Provider> &providers,
                      QString *error = nullptr);
QVector<QJsonObject> orderedAgentNodes(const QJsonObject &definition);
struct ResolvedWorkflow {
    QJsonObject preview;
    QJsonObject definition;
};
// Static resolution freezes tool access for every candidate. It never
// classifies the user's text or predicts a model's branch choice.
ResolvedWorkflow resolveWorkflow(const QJsonObject &definition, const QJsonObject &capabilities,
                                 const QString &trigger);

} // namespace wb
