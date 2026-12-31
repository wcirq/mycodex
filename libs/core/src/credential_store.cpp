#include <workbench/credential_store.hpp>

#include <QByteArray>
#include <QProcess>
#include <string>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincred.h>
#endif

namespace wb {
namespace {
#ifdef Q_OS_WIN
std::wstring target(const QString &id) { return (QStringLiteral("Workbench/API/") + id).toStdWString(); }
#else
QStringList attributes(const QString &id) { return {"application", "workbench", "provider", id}; }
#endif
}

bool CredentialStore::save(const QString &providerId, const QString &secret, QString *error) {
    if (providerId.isEmpty() || secret.isEmpty()) { if (error) *error = "模型 ID 或密钥为空"; return false; }
#ifdef Q_OS_WIN
    const auto name = target(providerId);
    QByteArray bytes = secret.toUtf8();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t *>(name.c_str());
    credential.CredentialBlobSize = static_cast<DWORD>(bytes.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<wchar_t *>(L"workbench");
    const bool ok = CredWriteW(&credential, 0) != 0;
    if (!ok && error) *error = QString("Windows 凭据管理器写入失败（错误 %1）").arg(GetLastError());
    return ok;
#else
    QProcess process;
    process.start("secret-tool", QStringList{"store", "--label=Workbench API Key"} + attributes(providerId));
    if (!process.waitForStarted(3000)) { if (error) *error = "未找到 secret-tool；请安装 libsecret-tools 或使用环境变量"; return false; }
    process.write(secret.toUtf8());
    process.closeWriteChannel();
    if (!process.waitForFinished(10000) || process.exitCode() != 0) { if (error) *error = "系统 Secret Service 未能保存密钥；请检查密钥环或使用环境变量"; return false; }
    return true;
#endif
}

QString CredentialStore::load(const QString &providerId) {
    if (providerId.isEmpty()) return {};
#ifdef Q_OS_WIN
    const auto name = target(providerId);
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(name.c_str(), CRED_TYPE_GENERIC, 0, &credential)) return {};
    const QString secret = QString::fromUtf8(reinterpret_cast<const char *>(credential->CredentialBlob), credential->CredentialBlobSize);
    CredFree(credential);
    return secret;
#else
    QProcess process;
    process.start("secret-tool", QStringList{"lookup"} + attributes(providerId));
    if (!process.waitForStarted(3000) || !process.waitForFinished(5000) || process.exitCode() != 0) return {};
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
#endif
}

bool CredentialStore::remove(const QString &providerId) {
    if (providerId.isEmpty()) return false;
#ifdef Q_OS_WIN
    const auto name = target(providerId);
    return CredDeleteW(name.c_str(), CRED_TYPE_GENERIC, 0) != 0;
#else
    QProcess process;
    process.start("secret-tool", QStringList{"clear"} + attributes(providerId));
    return process.waitForStarted(3000) && process.waitForFinished(5000) && process.exitCode() == 0;
#endif
}

} // namespace wb
