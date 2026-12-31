#include <workbench/gateway.hpp>

#include <QJsonDocument>
#include <QUuid>

#include <algorithm>

namespace wb {
namespace {
QString valueText(const QJsonValue &v) { return v.isString() ? v.toString() : QString(); }
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QJsonObject field(const QString &description) { return {{"type", "string"}, {"description", description}}; }
QJsonObject booleanField(const QString &description) { return {{"type", "boolean"}, {"description", description}}; }
QJsonObject integerField(const QString &description) { return {{"type", "integer"}, {"description", description}}; }
QJsonObject tool(const QString &name, const QString &description, const QJsonObject &properties, const QJsonArray &required) {
    return {{"name", name}, {"description", description}, {"parameters", QJsonObject{{"type", "object"}, {"properties", properties}, {"required", required}}}};
}
QJsonArray tools(const QString &kind) {
    QJsonArray raw;
    raw.append(tool("list_files", "列出项目文件的相对路径", {}, {}));
    raw.append(tool("read_file", "读取项目内的文本文件", {{"path", field("项目相对路径")}}, {"path"}));
    raw.append(tool("search_code", "在项目文本文件中搜索代码；返回路径、行号和匹配行，优先用它定位代码", {
        {"query", field("搜索词或正则表达式")}, {"glob", field("可选文件通配符，如 *.cpp")},
        {"regex", booleanField("是否按正则表达式搜索，默认 false")},
        {"case_sensitive", booleanField("是否区分大小写，默认 false")}}, {"query"}));
    raw.append(tool("apply_patch", "对项目内现有文本文件按唯一旧片段做局部替换；每项 old_text 必须在当前文件中恰好出现一次；应用会执行路径、版本和并发检查", {
        {"path", field("项目相对路径")},
        {"edits", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
            {"old_text", field("待替换的原文，包含足够上下文以确保唯一")}, {"new_text", field("替换后的原文")}}},
            {"required", QJsonArray{"old_text", "new_text"}}}}}}}, {"path", "edits"}));
    raw.append(tool("write_file", "在项目内创建新文件或在确有必要时替换整个小文件；应用会执行路径、版本和并发检查", {{"path", field("项目相对路径")}, {"content", field("完整新内容")}}, {"path", "content"}));
#ifdef Q_OS_WIN
    const QJsonObject shellField{{"type", "string"}, {"enum", QJsonArray{"cmd", "powershell"}},
                                 {"description", "命令解释器；默认 cmd，PowerShell 语法须选 powershell"}};
#else
    const QJsonObject shellField{{"type", "string"}, {"enum", QJsonArray{"sh"}},
                                 {"description", "命令解释器；默认 sh"}};
#endif
    raw.append(tool("run_command", "在项目目录执行构建、测试或其他命令；应用按风险和授权范围决定是否暂停审批，返回退出码和输出；当前目录不是访问沙箱", {
        {"command", field("完整命令")}, {"shell", shellField},
        {"timeout_ms", integerField("可选超时毫秒数，1000 到 300000")}}, {"command"}));
    raw.append(tool("start_background_job", "启动可独立查看进度的长时间项目命令；应用按风险和授权范围决定是否暂停审批，返回任务 ID；关闭进度窗口不会停止命令", {
        {"title", field("显示在进度窗口中的简短任务名称")},
        {"command", field("完整命令；进度行格式为 WB_PROGRESS: 后接 JSON，包含 percent、stage、detail")},
        {"shell", shellField},
        {"timeout_ms", integerField("可选超时毫秒数，1000 到 86400000，默认 3600000")}},
        {"title", "command"}));
    raw.append(tool("ask_user", "任务关键细节无法从项目推断时向用户提一个问题并等待回答", {
        {"question", field("清晰、可独立理解的问题")},
        {"options", QJsonObject{{"type", "array"}, {"items", field("可选答案")}}}}, {"question"}));
    QJsonArray result;
    for (const auto &v : raw) {
        const auto item = v.toObject();
        if (kind == "anthropic") result.append(QJsonObject{{"name", item.value("name")}, {"description", item.value("description")}, {"input_schema", item.value("parameters")}});
        else result.append(QJsonObject{{"type", "function"}, {"function", item}});
    }
    return result;
}
bool isClearlyCorruptCommandResult(const QString &content) {
    int replacementCharacters = 0;
    for (const QChar character : content) {
        if (character.unicode() == 0xfffd) ++replacementCharacters;
        if ((character.unicode() < 0x20 && character != QLatin1Char('\n')
             && character != QLatin1Char('\r') && character != QLatin1Char('\t')
             && character.unicode() != 0x1b)
            || character.unicode() == 0x7f) return true;
    }
    return replacementCharacters >= 2;
}
QJsonArray canonicalHistory(const QVector<Message> &messages) {
    QJsonArray result;
    for (const auto &m : messages) {
        if (m.role == "user") {
            QJsonObject item{{"role", "user"}, {"content", m.content}};
            if (m.meta.contains("attachment_payloads")) item.insert("__attachments", m.meta.value("attachment_payloads"));
            result.append(item);
        }
        else if (m.role == "assistant") {
            QJsonObject item{{"role", "assistant"}, {"content", m.content}};
            if (m.meta.contains("tool_calls")) item.insert("tool_calls", m.meta.value("tool_calls"));
            result.append(item);
        } else if (m.role == "tool") {
            const QString content = m.meta.value("name").toString() == "run_command" && isClearlyCorruptCommandResult(m.content)
                ? QStringLiteral("[历史命令输出包含乱码，原文已从模型上下文隐藏；请重新运行命令获取文本摘要。]")
                : m.content;
            result.append(QJsonObject{{"role", "tool"}, {"content", content},
                                      {"tool_call_id", m.meta.value("tool_call_id")}, {"name", m.meta.value("name")}});
        }
    }
    return result;
}
}

ModelRequest Gateway::build(const Provider &p, const QString &system, const QVector<Message> &messages,
                            const QString &key, bool includeTools, bool stream, const QJsonArray &extraTools) {
    ModelRequest r;
    QUrl endpoint(p.url);
    QString path = endpoint.path();
    while (path.endsWith('/')) path.chop(1);
    const QString suffix = p.kind == "anthropic" ? "/v1/messages" : p.kind == "ollama" ? "/api/chat" : "/chat/completions";
    if (!path.endsWith(suffix)) {
        if (p.kind == "openai" && path.isEmpty()) path = "/v1";
        if (p.kind == "anthropic" && path.endsWith("/v1")) path += "/messages";
        else if (p.kind == "ollama" && path.endsWith("/api")) path += "/chat";
        else path += suffix;
    }
    endpoint.setPath(path);
    r.url = endpoint;
    r.headers.insert("Content-Type", "application/json");
    if (p.kind == "anthropic") {
        r.headers.insert("anthropic-version", "2023-06-01");
        if (!key.isEmpty()) r.headers.insert("x-api-key", key.toUtf8());
        QJsonArray native;
        QJsonArray toolResults;
        const auto flush = [&]() { if (!toolResults.isEmpty()) { native.append(QJsonObject{{"role", "user"}, {"content", toolResults}}); toolResults = {}; } };
        for (const auto &v : canonicalHistory(messages)) {
            const auto m = v.toObject();
            const QString role = valueText(m.value("role"));
            if (role == "tool") { toolResults.append(QJsonObject{{"type", "tool_result"}, {"tool_use_id", m.value("tool_call_id")}, {"content", m.value("content")}}); continue; }
            flush();
            if (role == "user") {
                QJsonArray blocks;
                QString text = valueText(m.value("content"));
                for (const auto &value : m.value("__attachments").toArray()) {
                    const QJsonObject item = value.toObject();
                    if (item.value("kind") == "text") {
                        text += "\n\n[附件 " + item.value("name").toString() + "]\n"
                            + item.value("text").toString()
                            + (item.value("truncated").toBool() ? "\n[附件过长，内容已截断]" : "");
                    }
                }
                blocks.append(QJsonObject{{"type", "text"}, {"text", text}});
                for (const auto &value : m.value("__attachments").toArray()) {
                    const QJsonObject item = value.toObject();
                    if (item.value("kind") != "image") continue;
                    blocks.append(QJsonObject{{"type", "image"},
                                              {"source", QJsonObject{{"type", "base64"}, {"media_type", item.value("mime")}, {"data", item.value("data")}}}});
                }
                native.append(QJsonObject{{"role", "user"}, {"content", blocks}});
            }
            else if (role == "assistant") {
                QJsonArray blocks;
                if (!valueText(m.value("content")).isEmpty()) blocks.append(QJsonObject{{"type", "text"}, {"text", m.value("content")}});
                for (const auto &tcv : m.value("tool_calls").toArray()) {
                    const auto tc = tcv.toObject(); const auto fn = tc.value("function").toObject();
                    blocks.append(QJsonObject{{"type", "tool_use"}, {"id", tc.value("id")}, {"name", fn.value("name")}, {"input", QJsonDocument::fromJson(valueText(fn.value("arguments")).toUtf8()).object()}});
                }
                if (blocks.isEmpty()) blocks.append(QJsonObject{{"type", "text"}, {"text", " "}});
                native.append(QJsonObject{{"role", "assistant"}, {"content", blocks}});
            }
        }
        flush();
        r.body = {{"model", p.model}, {"max_tokens", 4096}, {"system", system}, {"messages", native}, {"stream", stream}};
        if (includeTools) {
            QJsonArray available = tools(p.kind);
            for (const QJsonValue &value : extraTools) {
                const QJsonObject item = value.toObject();
                available.append(QJsonObject{{"name", item.value("name")},
                                             {"description", item.value("description")},
                                             {"input_schema", item.value("parameters")}});
            }
            r.body.insert("tools", available);
        }
    } else {
        QJsonArray native;
        native.append(QJsonObject{{"role", "system"}, {"content", system}});
        for (const auto &v : canonicalHistory(messages)) {
            auto m = v.toObject(); const QString role = valueText(m.value("role"));
            if (role == "user" && m.contains("__attachments")) {
                QJsonArray parts;
                QString text = valueText(m.value("content"));
                for (const auto &value : m.value("__attachments").toArray()) {
                    const QJsonObject item = value.toObject();
                    if (item.value("kind") == "text") {
                        text += "\n\n[附件 " + item.value("name").toString() + "]\n"
                            + item.value("text").toString()
                            + (item.value("truncated").toBool() ? "\n[附件过长，内容已截断]" : "");
                    }
                }
                parts.append(QJsonObject{{"type", "text"}, {"text", text}});
                for (const auto &value : m.value("__attachments").toArray()) {
                    const QJsonObject item = value.toObject();
                    const QString kind = item.value("kind").toString();
                    if (kind != "image" && kind != "video") continue;
                    const QString url = "data:" + item.value("mime").toString() + ";base64," + item.value("data").toString();
                    parts.append(QJsonObject{{"type", kind == "video" ? "video_url" : "image_url"},
                                             {kind == "video" ? "video_url" : "image_url", QJsonObject{{"url", url}}}});
                }
                m.insert("content", parts);
                m.remove("__attachments");
            }
            if (role == "tool") {
                if (p.kind == "ollama") m.remove("tool_call_id");
                else m.remove("name");
            }
            if (role == "assistant" && p.kind == "ollama" && m.contains("tool_calls")) {
                QJsonArray calls;
                for (const auto &tcv : m.value("tool_calls").toArray()) {
                    const auto fn = tcv.toObject().value("function").toObject();
                    calls.append(QJsonObject{{"function", QJsonObject{{"name", fn.value("name")}, {"arguments", QJsonDocument::fromJson(valueText(fn.value("arguments")).toUtf8()).object()}}}});
                }
                m.insert("tool_calls", calls);
            }
            native.append(m);
        }
        r.body = {{"model", p.model}, {"messages", native}, {"stream", stream}};
        if (stream && p.kind == "openai" && endpoint.host().compare("api.openai.com", Qt::CaseInsensitive) == 0)
            r.body.insert("stream_options", QJsonObject{{"include_usage", true}});
        if (includeTools) {
            QJsonArray available = tools(p.kind);
            for (const QJsonValue &value : extraTools)
                available.append(QJsonObject{{"type", "function"}, {"function", value.toObject()}});
            r.body.insert("tools", available);
        }
        if (!key.isEmpty()) r.headers.insert("Authorization", "Bearer " + key.toUtf8());
    }
    return r;
}

ModelResponse Gateway::parse(const Provider &p, const QByteArray &bytes) {
    ModelResponse r;
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) { r.error = "模型响应不是有效 JSON"; return r; }
    const auto root = doc.object();
    if (root.contains("error")) { r.error = describeFailure(200, {}, bytes); return r; }
    if (p.kind == "anthropic") {
        for (const auto &v : root.value("content").toArray()) {
            const auto block = v.toObject();
            if (block.value("type") == "text") r.content += valueText(block.value("text"));
            else if (block.value("type") == "tool_use") r.calls.push_back({valueText(block.value("id")), valueText(block.value("name")), block.value("input").toObject()});
        }
        const auto u = root.value("usage").toObject();
        r.usageKnown = !u.isEmpty();
        r.inputTokens = u.value("input_tokens").toInteger() + u.value("cache_creation_input_tokens").toInteger() + u.value("cache_read_input_tokens").toInteger();
        r.outputTokens = u.value("output_tokens").toInteger();
    } else if (p.kind == "ollama") {
        const auto m = root.value("message").toObject();
        if (m.isEmpty()) { r.error = "Ollama 响应缺少 message"; return r; }
        r.content = valueText(m.value("content"));
        for (const auto &v : m.value("tool_calls").toArray()) {
            const auto fn = v.toObject().value("function").toObject();
            QJsonObject args = fn.value("arguments").toObject();
            if (args.isEmpty() && fn.value("arguments").isString()) args = QJsonDocument::fromJson(valueText(fn.value("arguments")).toUtf8()).object();
            r.calls.push_back({newId(), valueText(fn.value("name")), args});
        }
        r.usageKnown = root.contains("prompt_eval_count") && root.contains("eval_count");
        r.inputTokens = root.value("prompt_eval_count").toInteger(); r.outputTokens = root.value("eval_count").toInteger();
    } else {
        const auto choices = root.value("choices").toArray();
        if (choices.isEmpty()) { r.error = "模型响应缺少 choices"; return r; }
        const auto m = choices.first().toObject().value("message").toObject();
        r.content = valueText(m.value("content"));
        for (const auto &v : m.value("tool_calls").toArray()) {
            const auto tc = v.toObject(); const auto fn = tc.value("function").toObject();
            r.calls.push_back({valueText(tc.value("id")), valueText(fn.value("name")), QJsonDocument::fromJson(valueText(fn.value("arguments")).toUtf8()).object()});
        }
        const auto u = root.value("usage").toObject(); r.usageKnown = !u.isEmpty();
        r.inputTokens = u.value("prompt_tokens").toInteger(); r.outputTokens = u.value("completion_tokens").toInteger();
    }
    for (auto &call : r.calls) {
        if (call.id.isEmpty()) call.id = newId();
        if (call.name.isEmpty()) { r.error = "模型返回了无名称的工具调用"; return r; }
    }
    return r;
}

QString Gateway::describeFailure(int status, const QString &networkError, const QByteArray &body) {
    const auto root = QJsonDocument::fromJson(body).object();
    const auto error = root.value("error");
    QString detail = error.isObject() ? error.toObject().value("message").toString() : error.toString();
    if (detail.isEmpty()) detail = root.value("message").toString();
    if (detail.isEmpty()) detail = networkError;
    detail = detail.simplified().left(600);
    QString hint;
    if (status == 401 || status == 403) hint = "；请检查 API 密钥和账户权限";
    else if (status == 404) hint = "；请检查 API 地址和模型 ID";
    else if (status == 429) hint = "；请检查额度或稍后重试";
    else if (status == 0) hint = "；请检查网络、代理和 API 地址";
    return QString("模型连接失败（HTTP %1）：%2%3").arg(status).arg(detail, hint);
}

ModelStream::ModelStream(const Provider &provider) : provider_(provider) {}

QString ModelStream::append(const QByteArray &bytes) {
    if (bytes.isEmpty()) return {};
    if (raw_.size() < 8 * 1024 * 1024) raw_ += bytes.left(8 * 1024 * 1024 - raw_.size());
    pending_ += bytes;
    QString delta;
    int end;
    while ((end = pending_.indexOf('\n')) >= 0) {
        QByteArray line = pending_.left(end);
        pending_.remove(0, end + 1);
        if (line.endsWith('\r')) line.chop(1);
        delta += consumeLine(line);
    }
    if (pending_.size() > 1024 * 1024 && response_.error.isEmpty())
        response_.error = "模型流中的单行数据超过 1 MB";
    return delta;
}

QString ModelStream::consumeLine(const QByteArray &line) {
    QByteArray payload;
    if (provider_.kind == "ollama") {
        payload = line.trimmed();
    } else {
        if (!line.startsWith("data:")) return {};
        payload = line.mid(5).trimmed();
    }
    if (payload.isEmpty() || payload == "[DONE]") return {};
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (response_.error.isEmpty()) response_.error = "模型流包含无效 JSON：" + parseError.errorString();
        return {};
    }
    sawFrame_ = true;
    return consumeObject(doc.object());
}

QString ModelStream::consumeObject(const QJsonObject &root) {
    if (root.contains("error")) {
        const QJsonValue value = root.value("error");
        const QString message = value.isObject() ? value.toObject().value("message").toString() : value.toString();
        response_.error = message.isEmpty() ? "模型流返回错误" : message;
        return {};
    }
    QString deltaText;
    if (provider_.kind == "anthropic") {
        const QString type = valueText(root.value("type"));
        if (type == "message_start") {
            const QJsonObject usage = root.value("message").toObject().value("usage").toObject();
            if (!usage.isEmpty()) {
                response_.usageKnown = true;
                response_.inputTokens = usage.value("input_tokens").toInteger()
                    + usage.value("cache_creation_input_tokens").toInteger()
                    + usage.value("cache_read_input_tokens").toInteger();
            }
        } else if (type == "content_block_start") {
            const int index = root.value("index").toInt();
            const QJsonObject block = root.value("content_block").toObject();
            if (block.value("type") == "tool_use") {
                auto &part = calls_[index];
                part.id = valueText(block.value("id"));
                part.name = valueText(block.value("name"));
                part.input = block.value("input").toObject();
            } else if (block.value("type") == "text") {
                deltaText = valueText(block.value("text"));
            }
        } else if (type == "content_block_delta") {
            const int index = root.value("index").toInt();
            const QJsonObject delta = root.value("delta").toObject();
            if (delta.value("type") == "text_delta") deltaText = valueText(delta.value("text"));
            else if (delta.value("type") == "input_json_delta") calls_[index].arguments += valueText(delta.value("partial_json"));
        } else if (type == "message_delta") {
            const QJsonObject usage = root.value("usage").toObject();
            if (usage.contains("output_tokens")) {
                response_.usageKnown = true;
                response_.outputTokens = usage.value("output_tokens").toInteger();
            }
        }
    } else if (provider_.kind == "ollama") {
        const QJsonObject message = root.value("message").toObject();
        deltaText = valueText(message.value("content"));
        const QJsonArray toolCalls = message.value("tool_calls").toArray();
        for (int i = 0; i < toolCalls.size(); ++i) {
            const QJsonObject fn = toolCalls[i].toObject().value("function").toObject();
            auto &part = calls_[i];
            const QString name = valueText(fn.value("name"));
            if (!name.isEmpty()) part.name = name;
            if (fn.value("arguments").isObject()) part.input = fn.value("arguments").toObject();
            else if (fn.value("arguments").isString()) part.arguments += fn.value("arguments").toString();
        }
        if (root.value("done").toBool()) {
            response_.usageKnown = root.contains("prompt_eval_count") && root.contains("eval_count");
            response_.inputTokens = root.value("prompt_eval_count").toInteger();
            response_.outputTokens = root.value("eval_count").toInteger();
        }
    } else {
        const QJsonArray choices = root.value("choices").toArray();
        if (!choices.isEmpty()) {
            const QJsonObject delta = choices.first().toObject().value("delta").toObject();
            deltaText = valueText(delta.value("content"));
            const QJsonArray toolCalls = delta.value("tool_calls").toArray();
            for (int i = 0; i < toolCalls.size(); ++i) {
                const QJsonObject call = toolCalls[i].toObject();
                const int index = call.value("index").toInt(i);
                auto &part = calls_[index];
                const QString id = valueText(call.value("id"));
                if (!id.isEmpty()) part.id = id;
                const QJsonObject fn = call.value("function").toObject();
                const QString name = valueText(fn.value("name"));
                if (!name.isEmpty() && part.name != name) part.name += name;
                part.arguments += valueText(fn.value("arguments"));
            }
        }
        const QJsonObject usage = root.value("usage").toObject();
        if (!usage.isEmpty()) {
            response_.usageKnown = true;
            response_.inputTokens = usage.value("prompt_tokens").toInteger();
            response_.outputTokens = usage.value("completion_tokens").toInteger();
        }
    }
    response_.content += deltaText;
    return deltaText;
}

ModelResponse ModelStream::finish() {
    if (!pending_.trimmed().isEmpty() && (provider_.kind == "ollama" || pending_.startsWith("data:"))) {
        consumeLine(pending_);
        pending_.clear();
    }
    if (!sawFrame_) return Gateway::parse(provider_, raw_);
    QList<int> indexes = calls_.keys();
    std::sort(indexes.begin(), indexes.end());
    for (int index : indexes) {
        const PartialCall part = calls_.value(index);
        QJsonObject args = part.input;
        if (!part.arguments.isEmpty()) {
            QJsonParseError error;
            const QJsonDocument doc = QJsonDocument::fromJson(part.arguments.toUtf8(), &error);
            if (error.error != QJsonParseError::NoError || !doc.isObject()) {
                response_.error = "模型工具参数不是有效 JSON";
                break;
            }
            args = doc.object();
        }
        if (part.name.isEmpty()) { response_.error = "模型返回了无名称的工具调用"; break; }
        response_.calls.push_back({part.id.isEmpty() ? newId() : part.id, part.name, args});
    }
    return response_;
}

} // namespace wb
