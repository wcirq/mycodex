#include <workbench/model_catalog.hpp>

#include <QJsonObject>
#include <QStringList>

namespace wb {
QJsonArray modelCatalog() {
    struct Entry { const char *vendor; const char *model; const char *modalities; };
    // Curated chat/agent models from https://doc.zhizengzeng.com/doc-3979947 .
    // Image/video generation, transcription and embeddings use different APIs
    // and deliberately are not offered as coding-agent chat connections.
    static const Entry entries[] = {
        {"OpenAI", "gpt-5.3-codex", "text"},
        {"OpenAI", "gpt-5.4", "text,image"},
        {"Anthropic", "claude-sonnet-4-6", "text,image"},
        {"Anthropic", "claude-opus-4-6", "text,image"},
        {"Google", "gemini-3.1-pro-preview", "text,image"},
        {"Google", "gemini-3-flash-preview", "text,image"},
        {"DeepSeek", "deepseek-v4-flash", "text"},
        {"DeepSeek", "deepseek-v4-flash-vision-exp", "text,image"},
        {"阿里千问", "qwen3-coder-plus", "text"},
        {"阿里千问", "qwen3.5-plus", "text"},
        {"月之暗面", "kimi-k2.7-code", "text,image,video"},
        {"月之暗面", "kimi-k2.6", "text,image,video"},
        {"MiniMax", "MiniMax-M2.7", "text"},
        {"xAI", "grok-build-0.1", "text"},
    };
    QJsonArray models;
    for (const Entry &entry : entries) {
        QJsonArray modalities;
        for (const QString &modality : QString::fromLatin1(entry.modalities).split(',')) modalities.append(modality);
        models.append(QJsonObject{{"platformId", "zhizengzeng"}, {"vendor", QString::fromUtf8(entry.vendor)},
                                  {"model", QString::fromLatin1(entry.model)}, {"kind", "openai"},
                                  {"url", "https://api.zhizengzeng.com/v1"},
                                  {"credentialRef", "zhizengzeng:default"},
                                  {"modalities", modalities}});
    }
    return models;
}
}
