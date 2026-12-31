#pragma once

#include <QString>

namespace wb {

class PromptBuilder final {
public:
    static QString defaultBase();
    static bool isLegacyDefault(const QString &value);
    static QString compose(const QString &base, const QString &globalRules,
                           const QString &projectRules, const QString &projectPath);
};

} // namespace wb
