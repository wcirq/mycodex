#pragma once

#include <workbench/types.hpp>

#include <QVector>

namespace wb {

// A bounded, protocol-neutral conversation view for a single model request.
// The durable Store is never changed. This is a character cap, not a token cap;
// provider tokenization and system/tool overhead still need provider-side limits.
// If history exceeds the budget, older
// assistant/tool exchanges are omitted as whole groups so tool responses never
// arrive at a provider without the corresponding assistant call.
struct HistoryWindowResult {
    QVector<Message> messages;
    int omittedMessages = 0;
    qint64 originalCharacters = 0;
    qint64 sentCharacters = 0;
};

HistoryWindowResult buildHistoryWindow(const QVector<Message> &fullHistory,
                                       const QString &currentTurnPrompt,
                                       int maxCharacters = 48000);

} // namespace wb
