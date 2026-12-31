#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace wb {

struct Project { QString id; QString name; QString path; QString prompt; };
struct Session { QString id; QString projectId; QString title; QString providerId; QString createdAt; };
struct Provider {
    QString id;
    QString name;
    QString kind; // openai, anthropic, ollama
    QString url;
    QString model;
    QString keyEnv;
    QString platformId; // aggregator or direct provider; independent of wire protocol
    QString credentialRef; // shared key slot, defaults to this provider ID
    QStringList modalities; // supported input: text, image, video
    bool enabled = true;
};
struct Message { qint64 id = 0; QString sessionId; QString role; QString content; QJsonObject meta; QString createdAt; };
struct Usage { qint64 input = 0; qint64 output = 0; bool complete = true; };
struct ToolCall { QString id; QString name; QJsonObject args; };
struct BackgroundJobRequest {
    QString projectPath;
    QString sessionId;
    QString turnId;
    QString itemId;
    QString title;
    QString command;
    QString shell;
    int timeoutMs = 3600000;
};
struct Pending {
    QString name;
    QString target;
    QString oldContent;
    QString newContent;
    QString command;
    QString title;
    QStringList options;
    QString itemId;
    int timeoutMs = 120000;
    QString shell;
    bool isNewFile = false;
    QString conflictingSessionId;
    QString conflictingTurnId;
    QString conflictingItemId;
    QString approvalCategory;
    QString riskReason;
    QString approvalScopeHint;
    bool requiresExplicitApproval = false;
    QString autoApprovalScope;
    int confirmationStep = 0;
    int confirmationTotal = 0;
};
struct Schedule {
    QString id;
    QString projectId;
    QString sourceSessionId;
    QString name;
    QString prompt;
    QString providerId;
    int intervalMinutes = 0;
    QString nextAt;
    bool enabled = false;
};

} // namespace wb
