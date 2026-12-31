#pragma once

#include <QString>

namespace wb {

class CredentialStore final {
public:
    static bool save(const QString &providerId, const QString &secret, QString *error = nullptr);
    static QString load(const QString &providerId);
    static bool remove(const QString &providerId);
};

} // namespace wb
