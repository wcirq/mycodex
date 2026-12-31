#pragma once

#include <workbench/types.hpp>

#include <QJsonObject>
#include <QVector>

namespace wb {

// A project workflow is a single, ordered route from start through one or more
// agents to end. The structure is JSON so the desktop editor and RPC service
// can share it without linking the UI to the business library.
QJsonObject defaultWorkflow();
// Shared description of the product-wide execution stages. The agent chain is
// attached by Workbench and captured with each turn.
QJsonObject defaultExecutionFlow();
bool validateWorkflow(const QJsonObject &definition, const QVector<Provider> &providers,
                      QString *error = nullptr);
QVector<QJsonObject> orderedAgentNodes(const QJsonObject &definition);

} // namespace wb
