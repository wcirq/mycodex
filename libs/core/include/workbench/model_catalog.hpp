#pragma once

#include <QJsonArray>

namespace wb {
// Built-in suggestions only. Endpoint, protocol, model ID and input capabilities
// remain editable per connection, so other aggregators and direct APIs use the
// same provider record and gateway.
QJsonArray modelCatalog();
}
