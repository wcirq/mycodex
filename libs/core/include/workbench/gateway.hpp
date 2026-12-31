#pragma once

#include <workbench/types.hpp>

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QHash>
#include <QUrl>
#include <QVector>

namespace wb {

struct ModelRequest {
    QUrl url;
    QJsonObject body;
    QMap<QByteArray, QByteArray> headers;
};
struct ModelResponse {
    QString content;
    QVector<ToolCall> calls;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    bool usageKnown = false;
    QString error;
};

class Gateway final {
public:
    static ModelRequest build(const Provider &provider, const QString &system, const QVector<Message> &history,
                              const QString &key, bool includeTools = true, bool stream = false,
                              const QJsonArray &extraTools = {});
    static ModelResponse parse(const Provider &provider, const QByteArray &bytes);
    static QString describeFailure(int status, const QString &networkError, const QByteArray &body);
};

// Converts provider-specific SSE or newline-delimited JSON into one canonical response.
// append() returns only newly received assistant text, suitable for immediate UI display.
class ModelStream final {
public:
    explicit ModelStream(const Provider &provider);
    QString append(const QByteArray &bytes);
    ModelResponse finish();
    QByteArray rawBody() const { return raw_; }

private:
    struct PartialCall { QString id; QString name; QString arguments; QJsonObject input; };
    QString consumeLine(const QByteArray &line);
    QString consumeObject(const QJsonObject &value);
    Provider provider_;
    QByteArray pending_;
    QByteArray raw_;
    ModelResponse response_;
    QHash<int, PartialCall> calls_;
    bool sawFrame_ = false;
};

} // namespace wb
