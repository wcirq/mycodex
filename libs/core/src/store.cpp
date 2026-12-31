#include <workbench/store.hpp>
#include <workbench/workflow.hpp>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>
#include <QUuid>


namespace wb {
namespace {
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
QString nonNull(const QString &value) { return value.isNull() ? QStringLiteral("") : value; }

QString missingCapability(const QJsonObject &workflow, const QSet<QString> &available, const QSet<QString> *removed = nullptr) {
    auto owners = workflow.value("nodes").toArray();
    for (const auto &route : workflow.value("routes").toArray()) owners.append(route);
    owners.append(workflow.value("fallback").toObject());
    for (const auto &value : owners) {
        const auto owner = value.toObject();
        for (const auto &tool : owner.value("capabilityIds").toArray()) {
            const auto id = tool.toString();
            if (!available.contains(id) && (!removed || removed->contains(id)))
                return QStringLiteral("工作流「%1」引用了能力 %2，请先解除引用或改为停用").arg(owner.value("name").toString(), id);
        }
    }
    return {};
}
QSet<QString> configuredCapabilities(const QJsonArray &sources) {
    const auto &builtin = builtinCapabilityIds();
    QSet<QString> ids(builtin.cbegin(), builtin.cend());
    for (const auto &source : sources) ids.insert("source_" + source.toObject().value("id").toString());
    return ids;
}
}

Store::~Store() {
    const QString connection = db_.connectionName();
    if (db_.isValid()) db_.close();
    db_ = QSqlDatabase();
    if (!connection.isEmpty()) QSqlDatabase::removeDatabase(connection);
}

bool Store::open(const QString &dataDirectory, bool initializeSchema) {
    if (!QDir().mkpath(dataDirectory)) { error_ = "无法创建用户数据目录"; return false; }
    dataDirectory_ = dataDirectory;
    db_ = QSqlDatabase::addDatabase("QSQLITE", "workbench-" + newId());
    db_.setDatabaseName(QDir(dataDirectory).filePath("workbench.sqlite"));
    if (!db_.open()) { error_ = db_.lastError().text(); return false; }
    if (initializeSchema) return createSchema();
    // Additional concurrently running tasks use their own SQLite connection,
    // but the daemon's primary Workbench has already completed migrations.
    return execSql("PRAGMA foreign_keys=ON") && execSql("PRAGMA busy_timeout=3000");
}

bool Store::execSql(const QString &sql) const {
    QSqlQuery q(db_);
    if (!q.exec(sql)) { error_ = q.lastError().text(); return false; }
    return true;
}

bool Store::createSchema() {
    const bool created = execSql("PRAGMA foreign_keys=ON")
        && execSql("PRAGMA busy_timeout=3000")
        && execSql("PRAGMA journal_mode=WAL")
        && execSql("CREATE TABLE IF NOT EXISTS projects(id TEXT PRIMARY KEY, name TEXT NOT NULL, path TEXT NOT NULL UNIQUE, prompt TEXT NOT NULL DEFAULT '')")
        && execSql("CREATE TABLE IF NOT EXISTS workflows(project_id TEXT PRIMARY KEY, revision INTEGER NOT NULL, definition TEXT NOT NULL, FOREIGN KEY(project_id) REFERENCES projects(id))")
        && execSql("CREATE TABLE IF NOT EXISTS providers(id TEXT PRIMARY KEY, name TEXT NOT NULL, kind TEXT NOT NULL, url TEXT NOT NULL, model TEXT NOT NULL, key_env TEXT NOT NULL)")
        && execSql("CREATE TABLE IF NOT EXISTS sessions(id TEXT PRIMARY KEY, project_id TEXT NOT NULL, title TEXT NOT NULL, provider_id TEXT NOT NULL, created_at TEXT NOT NULL, FOREIGN KEY(project_id) REFERENCES projects(id))")
        && execSql("CREATE TABLE IF NOT EXISTS session_approvals(session_id TEXT PRIMARY KEY, enabled INTEGER NOT NULL, FOREIGN KEY(session_id) REFERENCES sessions(id))")
        && execSql("CREATE TABLE IF NOT EXISTS session_command_grants(session_id TEXT NOT NULL, tool_name TEXT NOT NULL, shell TEXT NOT NULL, command TEXT NOT NULL, project_root TEXT NOT NULL, PRIMARY KEY(session_id,tool_name,shell,command,project_root), FOREIGN KEY(session_id) REFERENCES sessions(id))")
        && execSql("CREATE TABLE IF NOT EXISTS messages(id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT NOT NULL, role TEXT NOT NULL, content TEXT NOT NULL, meta TEXT NOT NULL DEFAULT '{}', created_at TEXT NOT NULL, FOREIGN KEY(session_id) REFERENCES sessions(id))")
        && execSql("CREATE TABLE IF NOT EXISTS turns(id TEXT PRIMARY KEY, session_id TEXT NOT NULL, prompt TEXT NOT NULL, status TEXT NOT NULL, started_at TEXT NOT NULL, finished_at TEXT, reason TEXT NOT NULL DEFAULT '', FOREIGN KEY(session_id) REFERENCES sessions(id))")
        && execSql("CREATE INDEX IF NOT EXISTS turns_session_started ON turns(session_id, started_at)")
        && execSql("CREATE TABLE IF NOT EXISTS turn_events(id INTEGER PRIMARY KEY AUTOINCREMENT, turn_id TEXT NOT NULL, session_id TEXT NOT NULL, type TEXT NOT NULL, data TEXT NOT NULL, created_at TEXT NOT NULL, FOREIGN KEY(turn_id) REFERENCES turns(id), FOREIGN KEY(session_id) REFERENCES sessions(id))")
        && execSql("CREATE INDEX IF NOT EXISTS turn_events_session_id ON turn_events(session_id, id)")
        && execSql("CREATE INDEX IF NOT EXISTS turn_events_turn_id ON turn_events(turn_id, id)")
        && execSql("CREATE TABLE IF NOT EXISTS model_call_details(item_id TEXT PRIMARY KEY, turn_id TEXT NOT NULL, session_id TEXT NOT NULL, detail_json TEXT NOT NULL, request_body BLOB NOT NULL, FOREIGN KEY(turn_id) REFERENCES turns(id), FOREIGN KEY(session_id) REFERENCES sessions(id))")
        && execSql("CREATE INDEX IF NOT EXISTS model_call_details_turn_id ON model_call_details(turn_id)")
        && execSql("CREATE INDEX IF NOT EXISTS model_call_details_session_id ON model_call_details(session_id)")
        && execSql("CREATE TABLE IF NOT EXISTS usage(id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT NOT NULL, model TEXT NOT NULL, input_tokens INTEGER NOT NULL, output_tokens INTEGER NOT NULL, complete INTEGER NOT NULL, created_at TEXT NOT NULL)")
        && execSql("CREATE TABLE IF NOT EXISTS schedules(id TEXT PRIMARY KEY, project_id TEXT NOT NULL, source_session_id TEXT NOT NULL, name TEXT NOT NULL, prompt TEXT NOT NULL, provider_id TEXT NOT NULL, interval_minutes INTEGER NOT NULL, next_at TEXT NOT NULL, enabled INTEGER NOT NULL, FOREIGN KEY(project_id) REFERENCES projects(id))")
        && execSql("CREATE TABLE IF NOT EXISTS schedule_runs(id TEXT PRIMARY KEY, schedule_id TEXT NOT NULL, session_id TEXT, due_at TEXT NOT NULL, started_at TEXT NOT NULL, finished_at TEXT, status TEXT NOT NULL, UNIQUE(schedule_id,due_at))")
        && execSql("CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)");
    if (!created) return false;
    QSqlQuery columns(db_);
    if (!columns.exec("PRAGMA table_info(providers)")) { error_ = columns.lastError().text(); return false; }
    QStringList names;
    while (columns.next()) names << columns.value(1).toString();
    if (!names.contains("platform_id") && !execSql("ALTER TABLE providers ADD COLUMN platform_id TEXT NOT NULL DEFAULT 'custom'")) return false;
    if (!names.contains("credential_ref") && !execSql("ALTER TABLE providers ADD COLUMN credential_ref TEXT NOT NULL DEFAULT ''")) return false;
    if (!names.contains("modalities") && !execSql("ALTER TABLE providers ADD COLUMN modalities TEXT NOT NULL DEFAULT 'text'")) return false;
    if (!names.contains("enabled") && !execSql("ALTER TABLE providers ADD COLUMN enabled INTEGER NOT NULL DEFAULT 1")) return false;
    return execSql("CREATE TABLE IF NOT EXISTS attachments(id TEXT PRIMARY KEY, session_id TEXT NOT NULL, file_name TEXT NOT NULL, mime TEXT NOT NULL, size INTEGER NOT NULL, created_at TEXT NOT NULL, FOREIGN KEY(session_id) REFERENCES sessions(id) ON DELETE CASCADE)")
        && execSql("CREATE INDEX IF NOT EXISTS attachments_session_id ON attachments(session_id)");
}

QVector<Project> Store::projects() const {
    QVector<Project> items; QSqlQuery q(db_);
    if (!q.exec("SELECT id,name,path,prompt FROM projects ORDER BY name")) return items;
    while (q.next()) items.push_back({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString()});
    return items;
}
Project Store::project(const QString &id) const {
    QSqlQuery q(db_); q.prepare("SELECT id,name,path,prompt FROM projects WHERE id=?"); q.addBindValue(id);
    if (q.exec() && q.next()) return {q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString()};
    return {};
}
QString Store::addProject(const QString &path, const QString &name) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    if (canonical.isEmpty() || !QFileInfo(canonical).isDir()) { error_ = "项目目录不存在"; return {}; }
    for (const auto &p : projects()) if (p.path.compare(canonical,
#ifdef Q_OS_WIN
        Qt::CaseInsensitive
#else
        Qt::CaseSensitive
#endif
    ) == 0) return p.id;
    const QString id = newId(); QSqlQuery q(db_);
    q.prepare("INSERT INTO projects(id,name,path) VALUES(?,?,?)");
    q.addBindValue(id); q.addBindValue(name.isEmpty() ? QFileInfo(canonical).fileName() : name); q.addBindValue(canonical);
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    return id;
}
bool Store::updateProject(const QString &projectId, const QString &name, const QString &path) {
    const Project current = project(projectId);
    if (current.id.isEmpty()) { error_ = "项目不存在"; return false; }
    if (name.isNull() && path.isNull()) { error_ = "没有要更新的项目字段"; return false; }
    const QString updatedName = name.isNull() ? current.name : name.trimmed();
    if (updatedName.isEmpty() || updatedName.size() > 200) { error_ = "项目名称须为 1 到 200 字"; return false; }
    QString updatedPath = current.path;
    if (!path.isNull()) {
        updatedPath = QFileInfo(path).canonicalFilePath();
        if (updatedPath.isEmpty() || !QFileInfo(updatedPath).isDir()) { error_ = "项目目录不存在"; return false; }
        for (const auto &other : projects()) {
            if (other.id == projectId) continue;
            if (other.path.compare(updatedPath,
#ifdef Q_OS_WIN
                Qt::CaseInsensitive
#else
                Qt::CaseSensitive
#endif
            ) == 0) { error_ = "项目目录已被其他项目使用"; return false; }
        }
    }
    QSqlQuery q(db_);
    q.prepare("UPDATE projects SET name=?,path=? WHERE id=?");
    q.addBindValue(updatedName); q.addBindValue(updatedPath); q.addBindValue(projectId);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    if (q.numRowsAffected() != 1) { error_ = "项目不存在"; return false; }
    return true;
}
bool Store::deleteProject(const QString &projectId) {
    if (project(projectId).id.isEmpty()) { error_ = "项目不存在"; return false; }
    QStringList attachmentIds;
    QSqlQuery attachments(db_);
    attachments.prepare("SELECT id FROM attachments WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)");
    attachments.addBindValue(projectId);
    if (attachments.exec()) while (attachments.next()) attachmentIds << attachments.value(0).toString();
    if (!db_.transaction()) { error_ = db_.lastError().text(); return false; }
    const auto run = [this, &projectId](const QString &sql) {
        QSqlQuery q(db_); q.prepare(sql); q.addBindValue(projectId);
        if (!q.exec()) { error_ = q.lastError().text(); return false; }
        return true;
    };
    // schedule_runs and usage have no foreign keys in older databases, so clean
    // their references explicitly before deleting sessions and schedules.
    const bool ok = run("DELETE FROM schedule_runs WHERE schedule_id IN (SELECT id FROM schedules WHERE project_id=?)")
        && run("DELETE FROM workflows WHERE project_id=?")
        && run("UPDATE schedule_runs SET session_id=NULL WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM schedules WHERE project_id=?")
        && run("UPDATE schedules SET source_session_id='' WHERE source_session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM usage WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM model_call_details WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM turn_events WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM turns WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM messages WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM session_approvals WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM session_command_grants WHERE session_id IN (SELECT id FROM sessions WHERE project_id=?)")
        && run("DELETE FROM sessions WHERE project_id=?")
        && run("DELETE FROM projects WHERE id=?");
    if (!ok) { db_.rollback(); return false; }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return false; }
    for (const QString &id : attachmentIds) QFile::remove(QDir(dataDirectory_).filePath("attachments/" + id));
    return true;
}
bool Store::setProjectPrompt(const QString &id, const QString &prompt) {
    if (prompt.size() > 20000) { error_ = "项目规则超过 20000 字"; return false; }
    QSqlQuery q(db_); q.prepare("UPDATE projects SET prompt=? WHERE id=?"); q.addBindValue(nonNull(prompt)); q.addBindValue(id);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return q.numRowsAffected() > 0;
}
QJsonObject Store::withWorkflowRules(QJsonObject definition) const {
    const auto stageRules = generalFlowRules();
    if (stageRules.isEmpty()) return {};
    definition.insert("rules", stageRules.value("rules"));
    definition.insert("ruleRevision", stageRules.value("revision"));
    return definition;
}
QJsonObject Store::workflow(const QString &projectId) const {
    if (project(projectId).id.isEmpty()) { error_ = "项目不存在"; return {}; }
    QSqlQuery global(db_);
    global.prepare("SELECT value FROM settings WHERE key='global_agent_workflow'");
    if (!global.exec()) { error_ = global.lastError().text(); return {}; }
    if (global.next()) return globalWorkflow();
    QSqlQuery q(db_);
    q.prepare("SELECT revision,definition FROM workflows WHERE project_id=?");
    q.addBindValue(projectId);
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    if (!q.next()) return globalWorkflow();
    const QJsonDocument document = QJsonDocument::fromJson(q.value(1).toByteArray());
    if (!document.isObject()) { error_ = "工作流配置损坏"; return {}; }
    QJsonObject definition = upgradeWorkflow(document.object(), &error_);
    if (definition.isEmpty()) return {};
    definition.insert("revision", q.value(0).toInt());
    q.finish();
    QString validationError;
    if (!validateWorkflow(definition, providers(), &validationError)) {
        error_ = "工作流配置无效：" + validationError;
        return {};
    }
    return withWorkflowRules(definition);
}
QJsonObject Store::globalWorkflow() const {
    QSqlQuery q(db_);
    q.prepare("SELECT value FROM settings WHERE key='global_agent_workflow'");
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    if (!q.next()) {
        const auto config = capabilityConfig();
        if (config.isEmpty()) return {};
        return withWorkflowRules(specialistWorkflow(config));
    }
    const QJsonDocument document = QJsonDocument::fromJson(q.value(0).toByteArray());
    if (!document.isObject()) { error_ = "工作流配置损坏"; return {}; }
    const QJsonObject definition = upgradeWorkflow(document.object(), &error_);
    if (definition.isEmpty()) return {};
    QString validationError;
    if (!validateWorkflow(definition, providers(), &validationError)) {
        error_ = "工作流配置无效：" + validationError;
        return {};
    }
    return withWorkflowRules(definition);
}
QJsonObject Store::saveGlobalWorkflow(const QJsonObject &input, int expectedRevision) {
    if (expectedRevision < 0) { error_ = "工作流版本无效"; return {}; }
    const auto definition = upgradeWorkflow(input, &error_);
    if (definition.isEmpty()) return {};
    QString validationError;
    if (!validateWorkflow(definition, providers(), &validationError)) {
        error_ = validationError; return {};
    }
    if (!db_.transaction()) { error_ = db_.lastError().text(); return {}; }
    QSqlQuery existing(db_);
    existing.prepare("SELECT value FROM settings WHERE key='global_agent_workflow'");
    if (!existing.exec()) { error_ = existing.lastError().text(); db_.rollback(); return {}; }
    int revision = 0;
    if (existing.next()) {
        const QJsonDocument current = QJsonDocument::fromJson(existing.value(0).toByteArray());
        if (!current.isObject()) { error_ = "工作流配置损坏"; db_.rollback(); return {}; }
        revision = current.object().value("revision").toInt();
    }
    existing.finish();
    if (revision != expectedRevision) { error_ = "工作流已在其他窗口修改，请刷新"; db_.rollback(); return {}; }
    const auto config = capabilityConfig();
    if (config.isEmpty()) { db_.rollback(); return {}; }
    const auto missing = missingCapability(input, configuredCapabilities(config.value("sources").toArray()));
    if (!missing.isEmpty()) { error_ = missing; db_.rollback(); return {}; }
    const auto currentRules = generalFlowRules();
    if (currentRules.isEmpty()) { db_.rollback(); return {}; }
    if (definition.contains("rules")) {
        const int ruleRevision = definition.value("ruleRevision").toInt(-1);
        if (ruleRevision < 0 || ruleRevision != currentRules.value("revision").toInt()) {
            error_ = "工作流节点规则版本缺失或已在其他窗口修改，请刷新"; db_.rollback(); return {};
        }
        if (definition.value("rules") != currentRules.value("rules")
            && writeGeneralFlowRules(definition.value("rules").toObject(), ruleRevision).isEmpty()) {
            db_.rollback(); return {};
        }
    }
    QJsonObject saved = definition;
    // Keep a single source of truth for clients still using saveGeneralFlowRules.
    saved.remove("rules");
    saved.remove("ruleRevision");
    saved.insert("revision", revision + 1);
    QSqlQuery write(db_);
    write.prepare("INSERT INTO settings(key,value) VALUES('global_agent_workflow',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    write.addBindValue(QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
    if (!write.exec()) { error_ = write.lastError().text(); db_.rollback(); return {}; }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return {}; }
    return withWorkflowRules(saved);
}
QJsonObject Store::generalFlowRules() const {
    QSqlQuery q(db_);
    q.prepare("SELECT value FROM settings WHERE key='general_flow_rules'");
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    if (!q.next()) return {{"revision", 0}, {"rules", QJsonObject{}}};
    const QJsonDocument document = QJsonDocument::fromJson(q.value(0).toByteArray());
    if (!document.isObject()) { error_ = "工作流节点规则损坏"; return {}; }
    return document.object();
}
QJsonObject Store::saveGeneralFlowRules(const QJsonObject &rules, int expectedRevision) {
    if (!validateWorkflowRules(rules, &error_)) return {};
    if (!db_.transaction()) { error_ = db_.lastError().text(); return {}; }
    const auto saved = writeGeneralFlowRules(rules, expectedRevision);
    if (saved.isEmpty()) { db_.rollback(); return {}; }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return {}; }
    return saved;
}
QJsonObject Store::writeGeneralFlowRules(const QJsonObject &rules, int expectedRevision) {
    const QJsonObject current = generalFlowRules();
    if (current.isEmpty() || current.value("revision").toInt() != expectedRevision) {
        error_ = current.isEmpty() ? error_ : QStringLiteral("工作流节点规则已被其他窗口修改，请刷新");
        return {};
    }
    QJsonObject saved{{"revision", expectedRevision + 1}, {"rules", rules}};
    QSqlQuery write(db_);
    write.prepare("INSERT INTO settings(key,value) VALUES('general_flow_rules',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    write.addBindValue(QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
    if (!write.exec()) { error_ = write.lastError().text(); return {}; }
    return saved;
}
QJsonObject Store::capabilityConfig() const {
    QSqlQuery q(db_);
    if (!q.exec("SELECT value FROM settings WHERE key='capability_config'")) {
        error_ = q.lastError().text(); return {};
    }
    if (!q.next()) return {{"revision", 0}, {"sources", QJsonArray{QJsonObject{
        {"id", "web"}, {"kind", "web_search"}, {"name", QStringLiteral("互联网搜索（Bing RSS）")},
        {"enabled", true}, {"url", "https://www.bing.com/search?format=rss"},
        {"queryParam", "q"}, {"method", "GET"}}}}};
    const QJsonDocument document = QJsonDocument::fromJson(q.value(0).toByteArray());
    if (!document.isObject()) { error_ = "能力配置损坏"; return {}; }
    return document.object();
}
QJsonObject Store::saveCapabilityConfig(const QJsonObject &config, int expectedRevision) {
    if (expectedRevision < 0 || !config.value("sources").isArray()) {
        error_ = "能力配置格式无效"; return {};
    }
    const QJsonArray sources = config.value("sources").toArray();
    const QJsonObject builtinTools = config.value("builtinTools").toObject();
    const auto &builtinNames = builtinCapabilityIds();
    for (auto it = builtinTools.begin(); it != builtinTools.end(); ++it)
        if (!builtinNames.contains(it.key()) || !it.value().isBool()) {
            error_ = "内置工具状态无效"; return {};
        }
    if (sources.size() > 64) { error_ = "最多配置 64 个资料源"; return {}; }
    QSet<QString> ids;
    const QRegularExpression identifier("^[a-z][a-z0-9_-]{0,63}$");
    const QSet<QString> kinds{"web_search", "knowledge_http", "vector_http", "api_http", "database_sqlite", "crawler", "download", "mcp_stdio", "skills", "git"};
    QJsonArray sanitized;
    for (const QJsonValue &value : sources) {
        if (!value.isObject()) { error_ = "资料源格式无效"; return {}; }
        const QJsonObject source = value.toObject();
        const QString id = source.value("id").toString();
        const QString kind = source.value("kind").toString();
        if (!identifier.match(id).hasMatch() || ids.contains(id) || !kinds.contains(kind)
            || !source.value("name").isString() || source.value("name").toString().trimmed().isEmpty()
            || source.value("name").toString().size() > 100
            || !source.value("enabled").isBool()) {
            error_ = "资料源 ID、类型、名称或启用状态无效"; return {};
        }
        ids.insert(id);
        if (kind == "web_search" || kind == "knowledge_http" || kind == "vector_http" || kind == "api_http") {
            const QUrl endpoint(source.value("url").toString());
            if (!endpoint.isValid() || endpoint.host().isEmpty()
                || (endpoint.scheme() != "https" && !(endpoint.scheme() == "http"
                    && (endpoint.host() == "localhost" || endpoint.host() == "127.0.0.1"
                        || endpoint.host() == "::1")))) {
                error_ = "HTTP 资料源须提供 HTTPS 地址"; return {};
            }
            const QString keyEnv = source.value("keyEnv").toString();
            if (!keyEnv.isEmpty() && !QRegularExpression("^[A-Za-z_][A-Za-z_0-9]{0,99}$").match(keyEnv).hasMatch()) {
                error_ = "密钥环境变量名无效"; return {};
            }
            const QString method = source.value("method").toString("GET");
            if (method != "GET" && method != "POST") { error_ = "HTTP 资料源方法须为 GET 或 POST"; return {}; }
            const QString queryParam = source.value("queryParam").toString("q");
            if (!QRegularExpression("^[A-Za-z_][A-Za-z_0-9]{0,63}$").match(queryParam).hasMatch()) {
                error_ = "资料源查询字段名无效"; return {};
            }
        }
        if (kind == "crawler" || kind == "download") {
            const QJsonArray hosts = source.value("hosts").toArray();
            if (hosts.isEmpty() || hosts.size() > 32) { error_ = "网页或下载源须配置允许的主机"; return {}; }
            for (const QJsonValue &host : hosts)
                if (!host.isString() || host.toString().size() > 253 || host.toString().isEmpty()
                    || !QRegularExpression("^[A-Za-z0-9.-]+$").match(host.toString()).hasMatch()) {
                    error_ = "允许的主机名无效"; return {};
                }
        }
        if (kind == "database_sqlite" && source.value("path").toString().trimmed().isEmpty()) {
            error_ = "SQLite 资料源缺少数据库路径"; return {};
        }
        if (kind == "mcp_stdio" && (source.value("path").toString().trimmed().isEmpty()
            || source.value("toolName").toString().trimmed().isEmpty()
            || source.value("toolName").toString().size() > 100
            || (source.contains("arguments") && !source.value("arguments").isArray()))) {
            error_ = "MCP 服务须配置程序路径和工具名称"; return {};
        }
        if ((kind == "mcp_stdio" || kind == "api_http") && !source.value("readOnly").isBool()) {
            error_ = "MCP 或第三方 API 工具必须明确配置是否只读"; return {};
        }
        QJsonObject safe{{"id", id}, {"kind", kind}, {"name", source.value("name")},
                         {"enabled", source.value("enabled")}};
        for (const QString &key : {"url", "path", "toolName", "queryParam", "keyEnv", "method"})
            if (source.value(key).isString()) safe.insert(key, source.value(key));
        if (source.value("hosts").isArray()) safe.insert("hosts", source.value("hosts"));
        if (source.value("arguments").isArray()) safe.insert("arguments", source.value("arguments"));
        if (source.value("readOnly").isBool()) safe.insert("readOnly", source.value("readOnly"));
        sanitized.append(safe);
    }
    if (!db_.transaction()) { error_ = db_.lastError().text(); return {}; }
    const QJsonObject current = capabilityConfig();
    if (current.isEmpty() || current.value("revision").toInt(-1) != expectedRevision) {
        error_ = current.isEmpty() ? error_ : QStringLiteral("能力配置已在其他窗口修改，请刷新");
        db_.rollback(); return {};
    }
    const auto available = configuredCapabilities(sanitized);
    const auto removed = configuredCapabilities(current.value("sources").toArray()) - available;
    if (!removed.isEmpty()) {
        // Historical snapshots are immutable. Only currently editable definitions
        // hold references, and a global definition supersedes legacy project ones.
        QSqlQuery workflows(db_);
        if (!workflows.exec("SELECT value FROM settings WHERE key='global_agent_workflow' UNION ALL "
                            "SELECT definition FROM workflows WHERE NOT EXISTS "
                            "(SELECT 1 FROM settings WHERE key='global_agent_workflow')")) {
            error_ = workflows.lastError().text(); db_.rollback(); return {};
        }
        while (workflows.next()) {
            const auto definition = QJsonDocument::fromJson(workflows.value(0).toByteArray()).object();
            const auto missing = missingCapability(definition, available, &removed);
            if (!missing.isEmpty()) { error_ = missing; db_.rollback(); return {}; }
        }
    }
    QJsonObject saved{{"revision", expectedRevision + 1}, {"sources", sanitized},
                      {"builtinTools", builtinTools}};
    QSqlQuery q(db_);
    q.prepare("INSERT INTO settings(key,value) VALUES('capability_config',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    q.addBindValue(QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
    if (!q.exec()) { error_ = q.lastError().text(); db_.rollback(); return {}; }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return {}; }
    return saved;
}
QJsonObject Store::saveWorkflow(const QString &projectId, const QJsonObject &input, int expectedRevision) {
    if (project(projectId).id.isEmpty()) { error_ = "项目不存在"; return {}; }
    if (expectedRevision < 0) { error_ = "工作流版本无效"; return {}; }
    const auto definition = upgradeWorkflow(input, &error_);
    if (definition.isEmpty()) return {};
    QString validationError;
    if (!validateWorkflow(definition, providers(), &validationError)) {
        error_ = validationError; return {};
    }
    if (!db_.transaction()) { error_ = db_.lastError().text(); return {}; }
    QSqlQuery existing(db_);
    existing.prepare("SELECT revision FROM workflows WHERE project_id=?");
    existing.addBindValue(projectId);
    if (!existing.exec()) { error_ = existing.lastError().text(); db_.rollback(); return {}; }
    const bool savedBefore = existing.next();
    const int currentRevision = savedBefore ? existing.value(0).toInt() : 0;
    existing.finish();
    if (currentRevision != expectedRevision) {
        error_ = "工作流已被其他窗口修改，请刷新后重试";
        db_.rollback(); return {};
    }
    const auto config = capabilityConfig();
    if (config.isEmpty()) { db_.rollback(); return {}; }
    const auto missing = missingCapability(input, configuredCapabilities(config.value("sources").toArray()));
    if (!missing.isEmpty()) { error_ = missing; db_.rollback(); return {}; }
    QJsonObject saved = definition;
    saved.remove("rules");
    saved.remove("ruleRevision");
    saved.insert("revision", currentRevision + 1);
    const QByteArray serialized = QJsonDocument(saved).toJson(QJsonDocument::Compact);
    QSqlQuery write(db_);
    if (savedBefore) {
        write.prepare("UPDATE workflows SET revision=?,definition=? WHERE project_id=? AND revision=?");
        write.addBindValue(currentRevision + 1);
        write.addBindValue(QString::fromUtf8(serialized));
        write.addBindValue(projectId);
        write.addBindValue(currentRevision);
    } else {
        write.prepare("INSERT INTO workflows(project_id,revision,definition) VALUES(?,?,?)");
        write.addBindValue(projectId);
        write.addBindValue(currentRevision + 1);
        write.addBindValue(QString::fromUtf8(serialized));
    }
    if (!write.exec() || write.numRowsAffected() != 1) {
        error_ = write.lastError().text().isEmpty() ? QStringLiteral("工作流保存冲突") : write.lastError().text();
        db_.rollback(); return {};
    }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return {}; }
    return withWorkflowRules(saved);
}
QVector<Session> Store::sessions(const QString &projectId) const {
    QVector<Session> items; QSqlQuery q(db_);
    q.prepare("SELECT id,project_id,title,provider_id,created_at FROM sessions WHERE project_id=? ORDER BY created_at DESC"); q.addBindValue(projectId);
    if (!q.exec()) return items;
    while (q.next()) items.push_back({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString()});
    return items;
}
Session Store::session(const QString &id) const {
    QSqlQuery q(db_); q.prepare("SELECT id,project_id,title,provider_id,created_at FROM sessions WHERE id=?"); q.addBindValue(id);
    if (q.exec() && q.next()) return {q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString()};
    return {};
}
QString Store::addSession(const QString &projectId, const QString &title, const QString &providerId) {
    if (project(projectId).id.isEmpty()) { error_ = "项目不存在"; return {}; }
    if (provider(providerId).id.isEmpty()) { error_ = "模型连接不存在"; return {}; }
    const QString id = newId(); QSqlQuery q(db_);
    q.prepare("INSERT INTO sessions(id,project_id,title,provider_id,created_at) VALUES(?,?,?,?,?)");
    q.addBindValue(id); q.addBindValue(projectId); q.addBindValue(title.isEmpty() ? "新会话" : title); q.addBindValue(providerId); q.addBindValue(now());
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    return id;
}
bool Store::renameSession(const QString &sessionId, const QString &title) {
    const QString trimmed = title.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > 200) { error_ = "会话标题须为 1 到 200 字"; return false; }
    QSqlQuery q(db_); q.prepare("UPDATE sessions SET title=? WHERE id=?");
    q.addBindValue(trimmed); q.addBindValue(sessionId);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    if (q.numRowsAffected() != 1) { error_ = "会话不存在"; return false; }
    return true;
}
bool Store::sessionAutoApprove(const QString &sessionId) const {
    QSqlQuery q(db_);
    q.prepare("SELECT enabled FROM session_approvals WHERE session_id=?");
    q.addBindValue(sessionId);
    return q.exec() && q.next() && q.value(0).toInt() > 0;
}
bool Store::sessionFullAutoApprove(const QString &sessionId) const {
    QSqlQuery q(db_);
    q.prepare("SELECT enabled FROM session_approvals WHERE session_id=?");
    q.addBindValue(sessionId);
    return q.exec() && q.next() && q.value(0).toInt() == 2;
}
bool Store::setSessionFullAutoApprove(const QString &sessionId, bool enabled) {
    if (!enabled) return setSessionAutoApprove(sessionId, false);
    if (session(sessionId).id.isEmpty()) { error_ = "会话不存在"; return false; }
    QSqlQuery q(db_);
    q.prepare("INSERT INTO session_approvals(session_id,enabled) VALUES(?,?) ON CONFLICT(session_id) DO UPDATE SET enabled=excluded.enabled");
    q.addBindValue(sessionId);
    q.addBindValue(enabled ? 2 : 0);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
bool Store::setSessionAutoApprove(const QString &sessionId, bool enabled) {
    if (session(sessionId).id.isEmpty()) { error_ = "会话不存在"; return false; }
    if (!db_.transaction()) { error_ = db_.lastError().text(); return false; }
    QSqlQuery q(db_);
    q.prepare("INSERT INTO session_approvals(session_id,enabled) VALUES(?,?) ON CONFLICT(session_id) DO UPDATE SET enabled=excluded.enabled");
    q.addBindValue(sessionId);
    q.addBindValue(enabled ? 1 : 0);
    if (!q.exec()) { error_ = q.lastError().text(); db_.rollback(); return false; }
    if (!enabled) {
        QSqlQuery clear(db_);
        clear.prepare("DELETE FROM session_command_grants WHERE session_id=?");
        clear.addBindValue(sessionId);
        if (!clear.exec()) { error_ = clear.lastError().text(); db_.rollback(); return false; }
    }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return false; }
    return true;
}
bool Store::hasSessionCommandGrant(const QString &sessionId, const QString &toolName,
                                   const QString &shell, const QString &command,
                                   const QString &projectRoot) const {
    QSqlQuery q(db_);
    q.prepare("SELECT 1 FROM session_command_grants WHERE session_id=? AND tool_name=? AND shell=? AND command=? AND project_root=?");
    q.addBindValue(sessionId); q.addBindValue(nonNull(toolName)); q.addBindValue(nonNull(shell));
    q.addBindValue(nonNull(command)); q.addBindValue(nonNull(projectRoot));
    return q.exec() && q.next();
}
bool Store::addSessionCommandGrant(const QString &sessionId, const QString &toolName,
                                   const QString &shell, const QString &command,
                                   const QString &projectRoot) {
    if (session(sessionId).id.isEmpty()) { error_ = "会话不存在"; return false; }
    QSqlQuery q(db_);
    q.prepare("INSERT OR IGNORE INTO session_command_grants(session_id,tool_name,shell,command,project_root) VALUES(?,?,?,?,?)");
    q.addBindValue(sessionId); q.addBindValue(nonNull(toolName)); q.addBindValue(nonNull(shell));
    q.addBindValue(nonNull(command)); q.addBindValue(nonNull(projectRoot));
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
bool Store::removeSessionCommandGrant(const QString &sessionId, const QString &toolName,
                                      const QString &shell, const QString &command,
                                      const QString &projectRoot) {
    QSqlQuery q(db_);
    q.prepare("DELETE FROM session_command_grants WHERE session_id=? AND tool_name=? AND shell=? AND command=? AND project_root=?");
    q.addBindValue(sessionId); q.addBindValue(nonNull(toolName)); q.addBindValue(nonNull(shell));
    q.addBindValue(nonNull(command)); q.addBindValue(nonNull(projectRoot));
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
bool Store::deleteSession(const QString &sessionId) {
    if (session(sessionId).id.isEmpty()) { error_ = "会话不存在"; return false; }
    QStringList attachmentIds;
    QSqlQuery attachments(db_);
    attachments.prepare("SELECT id FROM attachments WHERE session_id=?");
    attachments.addBindValue(sessionId);
    if (attachments.exec()) while (attachments.next()) attachmentIds << attachments.value(0).toString();
    if (!db_.transaction()) { error_ = db_.lastError().text(); return false; }
    const auto run = [this, &sessionId](const QString &sql) {
        QSqlQuery q(db_); q.prepare(sql); q.addBindValue(sessionId);
        if (!q.exec()) { error_ = q.lastError().text(); return false; }
        return true;
    };
    const bool ok = run("UPDATE schedules SET source_session_id='' WHERE source_session_id=?")
        && run("UPDATE schedule_runs SET session_id=NULL WHERE session_id=?")
        && run("DELETE FROM usage WHERE session_id=?")
        && run("DELETE FROM model_call_details WHERE session_id=?")
        && run("DELETE FROM turn_events WHERE session_id=?")
        && run("DELETE FROM turns WHERE session_id=?")
        && run("DELETE FROM messages WHERE session_id=?")
        && run("DELETE FROM session_approvals WHERE session_id=?")
        && run("DELETE FROM session_command_grants WHERE session_id=?")
        && run("DELETE FROM sessions WHERE id=?");
    if (!ok) { db_.rollback(); return false; }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return false; }
    for (const QString &id : attachmentIds) QFile::remove(QDir(dataDirectory_).filePath("attachments/" + id));
    return true;
}
QString Store::branchSession(const QString &sessionId, const QString &title, qint64 throughMessageId) {
    const Session source = session(sessionId);
    if (source.id.isEmpty()) { error_ = "来源会话不存在"; return {}; }
    if (throughMessageId < 0) { error_ = "分支消息 ID 无效"; return {}; }
    const QVector<Message> history = messages(sessionId);
    if (throughMessageId > 0) {
        bool validCutoff = false;
        for (const auto &message : history) {
            if (message.id != throughMessageId) continue;
            if (message.role == "assistant" && !message.meta.value("tool_calls").toArray().isEmpty()) {
                error_ = "该助手消息含工具调用，不能作为分支点"; return {};
            }
            if (message.role == "assistant" && message.meta.value("workflow_internal").toBool()) {
                error_ = "该助手消息属于工作流中间步骤，不能作为分支点"; return {};
            }
            validCutoff = message.role == "user" || (message.role == "assistant" && !message.content.trimmed().isEmpty());
            break;
        }
        if (!validCutoff) { error_ = "所选消息不属于可分支的会话内容"; return {}; }
    }
    const QString branchTitle = title.trimmed().isEmpty() ? source.title + "（分支）" : title.trimmed();
    if (branchTitle.size() > 200) { error_ = "会话标题超过 200 字"; return {}; }
    if (!db_.transaction()) { error_ = db_.lastError().text(); return {}; }
    const QString id = addSession(source.projectId, branchTitle, source.providerId);
    if (id.isEmpty()) { db_.rollback(); return {}; }
    QSqlQuery copy(db_);
    copy.prepare("INSERT INTO messages(session_id,role,content,meta,created_at) VALUES(?,?,?,?,?)");
    for (const auto &message : history) {
        if (throughMessageId > 0 && message.id > throughMessageId) break;
        if (message.role != "user" && message.role != "assistant") continue;
        if (message.role == "assistant" && (message.content.trimmed().isEmpty()
            || !message.meta.value("tool_calls").toArray().isEmpty()
            || message.meta.value("workflow_internal").toBool())) continue;
        QJsonObject meta;
        if (message.role == "user") {
            QJsonArray copiedAttachments;
            for (const QJsonValue &value : message.meta.value("attachments").toArray()) {
                const QJsonObject original = value.toObject();
                const QByteArray bytes = attachmentBytes(sessionId, original.value("id").toString());
                if (bytes.isEmpty()) { error_ = "分支附件已丢失"; db_.rollback(); return {}; }
                const QJsonObject clone = importAttachment(id, original.value("name").toString(), bytes,
                                                           original.value("mime").toString());
                if (clone.isEmpty()) { db_.rollback(); return {}; }
                copiedAttachments.append(clone);
            }
            if (!copiedAttachments.isEmpty()) meta.insert("attachments", copiedAttachments);
        }
        copy.bindValue(0, id); copy.bindValue(1, message.role);
        copy.bindValue(2, message.content);
        copy.bindValue(3, QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact)));
        copy.bindValue(4, message.createdAt);
        if (!copy.exec()) { error_ = copy.lastError().text(); db_.rollback(); return {}; }
    }
    if (!db_.commit()) { error_ = db_.lastError().text(); db_.rollback(); return {}; }
    return id;
}
QVector<Message> Store::messages(const QString &sessionId) const {
    QVector<Message> items; QSqlQuery q(db_);
    q.prepare("SELECT id,session_id,role,content,meta,created_at FROM messages WHERE session_id=? ORDER BY id"); q.addBindValue(sessionId);
    if (!q.exec()) return items;
    while (q.next()) items.push_back({q.value(0).toLongLong(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), QJsonDocument::fromJson(q.value(4).toByteArray()).object(), q.value(5).toString()});
    return items;
}
qint64 Store::appendMessage(const QString &sessionId, const QString &role, const QString &content, const QJsonObject &meta) {
    QSqlQuery q(db_); q.prepare("INSERT INTO messages(session_id,role,content,meta,created_at) VALUES(?,?,?,?,?)");
    q.addBindValue(sessionId); q.addBindValue(role); q.addBindValue(nonNull(content)); q.addBindValue(QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact))); q.addBindValue(now());
    if (!q.exec()) { error_ = q.lastError().text(); return 0; }
    return q.lastInsertId().toLongLong();
}
bool Store::publishWorkflowAnswer(const QString &sessionId,qint64 id) {
    QSqlQuery q(db_);
    q.prepare("SELECT meta FROM messages WHERE id=? AND session_id=? AND role='assistant'");
    q.addBindValue(id); q.addBindValue(sessionId);
    if (!q.exec() || !q.next()) {error_="找不到本轮工作流的最终答复"; return false;}
    auto meta=QJsonDocument::fromJson(q.value(0).toByteArray()).object();
    if (!meta.contains("workflow_internal")) return true;
    meta.remove("workflow_internal");
    q.finish();
    q.prepare("UPDATE messages SET meta=? WHERE id=? AND session_id=? AND role='assistant'");
    q.addBindValue(QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact)));
    q.addBindValue(id); q.addBindValue(sessionId);
    if (!q.exec() || q.numRowsAffected()!=1) {error_="工作流答复发布失败"; return false;}
    return true;
}
QString Store::beginTurn(const QString &sessionId, const QString &prompt) {
    if (session(sessionId).id.isEmpty()) { error_ = "会话不存在"; return {}; }
    const QString id = newId();
    QSqlQuery q(db_);
    q.prepare("INSERT INTO turns(id,session_id,prompt,status,started_at) VALUES(?,?,?,'inProgress',?)");
    q.addBindValue(id);
    q.addBindValue(sessionId);
    q.addBindValue(prompt);
    q.addBindValue(now());
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    return id;
}
bool Store::finishTurn(const QString &turnId, const QString &status, const QString &reason) {
    if (!QStringList{"completed", "failed", "interrupted"}.contains(status)) { error_ = "轮次状态无效"; return false; }
    QSqlQuery q(db_);
    q.prepare("UPDATE turns SET status=?,finished_at=?,reason=? WHERE id=? AND status='inProgress'");
    q.addBindValue(status);
    q.addBindValue(now());
    q.addBindValue(nonNull(reason));
    q.addBindValue(turnId);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    if (q.numRowsAffected() != 1) { error_ = "轮次不存在或已结束"; return false; }
    return true;
}
QVector<TurnRecord> Store::turns(const QString &sessionId) const {
    QVector<TurnRecord> items;
    QSqlQuery q(db_);
    q.prepare("SELECT id,session_id,prompt,status,started_at,finished_at,reason FROM turns WHERE session_id=? ORDER BY started_at,id");
    q.addBindValue(sessionId);
    if (!q.exec()) { error_ = q.lastError().text(); return items; }
    while (q.next()) items.push_back({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString(), q.value(5).toString(), q.value(6).toString()});
    return items;
}
qint64 Store::appendEvent(const QString &turnId, const QString &type, const QJsonObject &data) {
    if (type.isEmpty()) { error_ = "事件类型为空"; return 0; }
    QSqlQuery q(db_);
    q.prepare("INSERT INTO turn_events(turn_id,session_id,type,data,created_at) SELECT id,session_id,?,?,? FROM turns WHERE id=?");
    q.addBindValue(type);
    q.addBindValue(QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
    q.addBindValue(now());
    q.addBindValue(turnId);
    if (!q.exec()) { error_ = q.lastError().text(); return 0; }
    if (q.numRowsAffected() != 1) { error_ = "事件所属轮次不存在"; return 0; }
    return q.lastInsertId().toLongLong();
}
QVector<StoredEvent> Store::events(const QString &sessionId, qint64 afterId, int limit,
                                   const QString &turnId) const {
    QVector<StoredEvent> items;
    QSqlQuery q(db_);
    q.prepare(QStringLiteral("SELECT id,turn_id,session_id,type,data,created_at FROM turn_events WHERE session_id=? AND id>?")
              + (turnId.isEmpty() ? QString() : QStringLiteral(" AND turn_id=?"))
              + QStringLiteral(" ORDER BY id LIMIT ?"));
    q.addBindValue(sessionId);
    q.addBindValue(qMax<qint64>(0, afterId));
    if (!turnId.isEmpty()) q.addBindValue(turnId);
    q.addBindValue(qBound(1, limit, 1000));
    if (!q.exec()) { error_ = q.lastError().text(); return items; }
    while (q.next()) items.push_back({q.value(0).toLongLong(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), QJsonDocument::fromJson(q.value(4).toByteArray()).object(), q.value(5).toString()});
    return items;
}
bool Store::saveModelCallDetail(const QString &itemId, const QString &turnId,
                                const QJsonObject &detail, const QByteArray &requestBody) {
    if (itemId.isEmpty() || turnId.isEmpty() || requestBody.isEmpty()) {
        error_ = "模型请求快照缺少标识或请求体";
        return false;
    }
    QSqlQuery q(db_);
    q.prepare("INSERT INTO model_call_details(item_id,turn_id,session_id,detail_json,request_body) "
              "SELECT ?,id,session_id,?,? FROM turns WHERE id=?");
    q.addBindValue(itemId);
    q.addBindValue(QString::fromUtf8(QJsonDocument(detail).toJson(QJsonDocument::Compact)));
    // Keep the exact UTF-8 bytes passed to QNetworkAccessManager, independently
    // from paginated events and without retaining Authorization headers.
    q.addBindValue(qCompress(requestBody, 9));
    q.addBindValue(turnId);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    if (q.numRowsAffected() != 1) { error_ = "模型请求所属轮次不存在"; return false; }
    return true;
}
QJsonObject Store::modelCallDetail(const QString &itemId, int bodyOffset, int bodyLimit) const {
    if (itemId.isEmpty()) return {};
    QSqlQuery q(db_);
    q.prepare("SELECT turn_id,session_id,detail_json,request_body FROM model_call_details WHERE item_id=?");
    q.addBindValue(itemId);
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    if (!q.next()) return {};
    QJsonObject result = QJsonDocument::fromJson(q.value(2).toByteArray()).object();
    const QByteArray requestBody = qUncompress(q.value(3).toByteArray());
    if (requestBody.isEmpty()) { error_ = "模型请求快照损坏"; return {}; }
    const QString body = QString::fromUtf8(requestBody);
    // Very large user inputs still remain available in the exact, paged request
    // body. Keep this single RPC response comfortably below the client frame limit.
    for (const QString &field : {QStringLiteral("turnPrompt"), QStringLiteral("latestInput")}) {
        const QString value = result.value(field).toString();
        if (value.size() > 200000) {
            result.insert(field, value.left(200000));
            result.insert(field + "Truncated", true);
        }
    }
    int offset = qBound(0, bodyOffset, body.size());
    if (offset > 0 && offset < body.size() && body.at(offset).isLowSurrogate()) --offset;
    int nextOffset = qMin(body.size(), offset + qBound(1, bodyLimit, 400000));
    if (nextOffset < body.size() && body.at(nextOffset - 1).isHighSurrogate()) ++nextOffset;
    result.insert("itemId", itemId);
    result.insert("turnId", q.value(0).toString());
    result.insert("sessionId", q.value(1).toString());
    result.insert("requestBodyText", body.mid(offset, nextOffset - offset));
    result.insert("requestBodyChars", body.size());
    result.insert("bodyOffset", offset);
    result.insert("bodyNextOffset", nextOffset);
    result.insert("hasMore", nextOffset < body.size());
    return result;
}
Usage Store::usage(const QString &sessionId) const {
    Usage u; QSqlQuery q(db_);
    q.prepare("SELECT COALESCE(SUM(input_tokens),0),COALESCE(SUM(output_tokens),0),COALESCE(MIN(complete),1) FROM usage WHERE session_id=?"); q.addBindValue(sessionId);
    if (q.exec() && q.next()) { u.input = q.value(0).toLongLong(); u.output = q.value(1).toLongLong(); u.complete = q.value(2).toInt() != 0; }
    return u;
}
bool Store::addUsage(const QString &sessionId, const QString &model, qint64 input, qint64 output, bool complete) {
    QSqlQuery q(db_); q.prepare("INSERT INTO usage(session_id,model,input_tokens,output_tokens,complete,created_at) VALUES(?,?,?,?,?,?)");
    q.addBindValue(sessionId); q.addBindValue(model); q.addBindValue(input); q.addBindValue(output); q.addBindValue(complete ? 1 : 0); q.addBindValue(now());
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
QVector<Provider> Store::providers() const {
    QVector<Provider> items; QSqlQuery q(db_);
    if (!q.exec("SELECT id,name,kind,url,model,key_env,platform_id,credential_ref,modalities,enabled FROM providers ORDER BY name")) return items;
    while (q.next()) items.push_back({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString(), q.value(5).toString(), q.value(6).toString(), q.value(7).toString(), q.value(8).toString().split(',', Qt::SkipEmptyParts), q.value(9).toBool()});
    return items;
}
Provider Store::provider(const QString &id) const {
    QSqlQuery q(db_); q.prepare("SELECT id,name,kind,url,model,key_env,platform_id,credential_ref,modalities,enabled FROM providers WHERE id=?"); q.addBindValue(id);
    if (q.exec() && q.next()) return {q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString(), q.value(5).toString(), q.value(6).toString(), q.value(7).toString(), q.value(8).toString().split(',', Qt::SkipEmptyParts), q.value(9).toBool()};
    return {};
}
QString Store::saveProvider(Provider p) {
    if (p.id.isEmpty()) p.id = newId();
    if (p.name.trimmed().isEmpty() || (p.model.trimmed().isEmpty() && p.kind != "ollama") || !QStringList{"openai","anthropic","ollama"}.contains(p.kind)) { error_ = "请填写连接名称、协议和模型 ID"; return {}; }
    const QUrl url(p.url);
    if (!url.isValid() || !QStringList{"http","https"}.contains(url.scheme())) { error_ = "API 地址必须是 HTTP 或 HTTPS URL"; return {}; }
    if (p.platformId.isEmpty()) p.platformId = "custom";
    if (p.credentialRef.isEmpty()) p.credentialRef = p.id;
    if (p.modalities.isEmpty()) p.modalities = {"text"};
    QSqlQuery q(db_); q.prepare("INSERT INTO providers(id,name,kind,url,model,key_env,platform_id,credential_ref,modalities,enabled) VALUES(?,?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET name=excluded.name,kind=excluded.kind,url=excluded.url,model=excluded.model,key_env=excluded.key_env,platform_id=excluded.platform_id,credential_ref=excluded.credential_ref,modalities=excluded.modalities,enabled=excluded.enabled");
    q.addBindValue(p.id); q.addBindValue(p.name); q.addBindValue(p.kind); q.addBindValue(p.url); q.addBindValue(nonNull(p.model)); q.addBindValue(nonNull(p.keyEnv)); q.addBindValue(p.platformId); q.addBindValue(p.credentialRef); q.addBindValue(p.modalities.join(',')); q.addBindValue(p.enabled ? 1 : 0);
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    return p.id;
}
bool Store::setProviderEnabled(const QString &id, bool enabled) {
    if (provider(id).id.isEmpty()) { error_ = "模型连接不存在"; return false; }
    QSqlQuery q(db_); q.prepare("UPDATE providers SET enabled=? WHERE id=?");
    q.addBindValue(enabled ? 1 : 0); q.addBindValue(id);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
bool Store::deleteProvider(const QString &id) {
    if (provider(id).id.isEmpty()) { error_ = "模型连接不存在"; return false; }
    for (const QString &table : {QStringLiteral("sessions"), QStringLiteral("schedules")}) {
        QSqlQuery q(db_); q.prepare("SELECT 1 FROM " + table + " WHERE provider_id=? LIMIT 1"); q.addBindValue(id);
        if (!q.exec()) { error_ = q.lastError().text(); return false; }
        if (q.next()) { error_ = "模型连接已被会话或定时任务使用；可以先停用"; return false; }
    }
    QSqlQuery workflows(db_);
    if (!workflows.exec("SELECT definition FROM workflows UNION ALL SELECT value FROM settings WHERE key='global_agent_workflow'")) {
        error_ = workflows.lastError().text(); return false;
    }
    while (workflows.next()) {
        for (const QJsonValue &value : QJsonDocument::fromJson(workflows.value(0).toByteArray()).object().value("nodes").toArray())
            if (value.toObject().value("providerId").toString() == id) {
                error_ = "模型连接已被智能体引用；可以先停用"; return false;
            }
    }
    QSqlQuery q(db_); q.prepare("DELETE FROM providers WHERE id=?"); q.addBindValue(id);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
QJsonObject Store::importAttachment(const QString &sessionId, const QString &fileName,
                                    const QByteArray &bytes, const QString &mime) {
    if (session(sessionId).id.isEmpty()) { error_ = "会话不存在"; return {}; }
    if (bytes.isEmpty() || bytes.size() > 20 * 1024 * 1024) { error_ = "附件必须非空且不超过 20 MiB"; return {}; }
    QString name = QFileInfo(fileName).fileName();
    if (name.isEmpty() || name == "." || name == "..") name = "attachment";
    const QString id = newId();
    const QString dir = QDir(dataDirectory_).filePath("attachments");
    if (!QDir().mkpath(dir)) { error_ = "无法创建附件目录"; return {}; }
    QSaveFile file(QDir(dir).filePath(id));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        error_ = "无法保存附件"; return {};
    }
    QSqlQuery q(db_);
    q.prepare("INSERT INTO attachments(id,session_id,file_name,mime,size,created_at) VALUES(?,?,?,?,?,?)");
    q.addBindValue(id); q.addBindValue(sessionId); q.addBindValue(name); q.addBindValue(mime);
    q.addBindValue(bytes.size()); q.addBindValue(now());
    if (!q.exec()) { QFile::remove(QDir(dir).filePath(id)); error_ = q.lastError().text(); return {}; }
    return {{"id", id}, {"name", name}, {"mime", mime}, {"size", bytes.size()}};
}
QJsonObject Store::attachment(const QString &sessionId, const QString &attachmentId) const {
    QSqlQuery q(db_);
    q.prepare("SELECT id,file_name,mime,size FROM attachments WHERE id=? AND session_id=?");
    q.addBindValue(attachmentId); q.addBindValue(sessionId);
    if (!q.exec() || !q.next()) return {};
    return {{"id", q.value(0).toString()}, {"name", q.value(1).toString()},
            {"mime", q.value(2).toString()}, {"size", q.value(3).toLongLong()}};
}
QByteArray Store::attachmentBytes(const QString &sessionId, const QString &attachmentId) const {
    if (attachment(sessionId, attachmentId).isEmpty()) return {};
    QFile file(QDir(dataDirectory_).filePath("attachments/" + attachmentId));
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
QString Store::globalPrompt() const {
    QSqlQuery q(db_); q.prepare("SELECT value FROM settings WHERE key='global_prompt'");
    return q.exec() && q.next() ? q.value(0).toString() : QString();
}
bool Store::setGlobalPrompt(const QString &prompt) {
    if (prompt.size() > 20000) { error_ = "全局提示词超过 20000 字"; return false; }
    QSqlQuery q(db_); q.prepare("INSERT INTO settings(key,value) VALUES('global_prompt',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"); q.addBindValue(nonNull(prompt));
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}

QString Store::basePrompt() const {
    QSqlQuery q(db_); q.prepare("SELECT value FROM settings WHERE key='base_prompt'");
    return q.exec() && q.next() ? q.value(0).toString() : QString();
}
bool Store::setBasePrompt(const QString &prompt) {
    if (prompt.size() > 20000) { error_ = "基础提示词超过 20000 字"; return false; }
    QSqlQuery q(db_); q.prepare("INSERT INTO settings(key,value) VALUES('base_prompt',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"); q.addBindValue(nonNull(prompt));
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}

int Store::modelCallCheckpoint() const {
    QSqlQuery q(db_);
    q.prepare("SELECT value FROM settings WHERE key='model_call_checkpoint'");
    if (!q.exec() || !q.next()) return 40;
    bool valid = false;
    const int value = q.value(0).toString().toInt(&valid);
    return valid && value >= 10 && value <= 200 ? value : 40;
}

bool Store::setModelCallCheckpoint(int value) {
    if (value < 10 || value > 200) { error_ = "模型调用检查点必须在 10 到 200 次之间"; return false; }
    QSqlQuery q(db_);
    q.prepare("INSERT INTO settings(key,value) VALUES('model_call_checkpoint',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    q.addBindValue(QString::number(value));
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}

QVector<Schedule> Store::schedules(const QString &projectId) const {
    QVector<Schedule> items; QSqlQuery q(db_);
    if (projectId.isEmpty()) q.prepare("SELECT id,project_id,source_session_id,name,prompt,provider_id,interval_minutes,next_at,enabled FROM schedules ORDER BY next_at");
    else { q.prepare("SELECT id,project_id,source_session_id,name,prompt,provider_id,interval_minutes,next_at,enabled FROM schedules WHERE project_id=? ORDER BY next_at"); q.addBindValue(projectId); }
    if (!q.exec()) return items;
    while (q.next()) items.push_back({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(), q.value(4).toString(), q.value(5).toString(), q.value(6).toInt(), q.value(7).toString(), q.value(8).toBool()});
    return items;
}
Schedule Store::schedule(const QString &id) const {
    for (const auto &value : schedules()) if (value.id == id) return value;
    return {};
}
QString Store::addSchedule(const Schedule &value) {
    if (project(value.projectId).id.isEmpty() || provider(value.providerId).id.isEmpty() || value.name.trimmed().isEmpty() || value.prompt.trimmed().isEmpty() || value.intervalMinutes < 1 || value.intervalMinutes > 10080) {
        error_ = "定时规则参数无效"; return {};
    }
    if (!value.sourceSessionId.isEmpty() && session(value.sourceSessionId).projectId != value.projectId) { error_ = "来源会话不属于当前项目"; return {}; }
    const QString id = newId(); QSqlQuery q(db_);
    q.prepare("INSERT INTO schedules(id,project_id,source_session_id,name,prompt,provider_id,interval_minutes,next_at,enabled) VALUES(?,?,?,?,?,?,?,?,1)");
    q.addBindValue(id); q.addBindValue(value.projectId); q.addBindValue(nonNull(value.sourceSessionId)); q.addBindValue(value.name); q.addBindValue(value.prompt); q.addBindValue(value.providerId); q.addBindValue(value.intervalMinutes);
    q.addBindValue(QDateTime::currentDateTimeUtc().addSecs(value.intervalMinutes * 60).toString(Qt::ISODateWithMs));
    if (!q.exec()) { error_ = q.lastError().text(); return {}; }
    return id;
}
bool Store::setScheduleEnabled(const QString &id, bool enabled) {
    QSqlQuery q(db_); q.prepare("UPDATE schedules SET enabled=? WHERE id=?"); q.addBindValue(enabled ? 1 : 0); q.addBindValue(id);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return q.numRowsAffected() > 0;
}
QString Store::beginScheduleRun(const QString &id, bool force) {
    const auto value = schedule(id);
    if (value.id.isEmpty() || !value.enabled) { error_ = "定时规则不存在或已暂停"; return {}; }
    const auto nowTime = QDateTime::currentDateTimeUtc();
    if (!force && QDateTime::fromString(value.nextAt, Qt::ISODateWithMs) > nowTime) { error_ = "尚未到运行时间"; return {}; }
    if (!db_.transaction()) { error_ = db_.lastError().text(); return {}; }
    const QString runId = newId();
    const QString dueAt = force ? nowTime.toString(Qt::ISODateWithMs) : value.nextAt;
    QSqlQuery insert(db_); insert.prepare("INSERT INTO schedule_runs(id,schedule_id,due_at,started_at,status) VALUES(?,?,?,?,?)");
    insert.addBindValue(runId); insert.addBindValue(id); insert.addBindValue(dueAt); insert.addBindValue(now()); insert.addBindValue("running");
    if (!insert.exec()) { error_ = insert.lastError().text(); db_.rollback(); return {}; }
    if (!force) {
        QSqlQuery advance(db_); advance.prepare("UPDATE schedules SET next_at=? WHERE id=? AND next_at=?");
        advance.addBindValue(nowTime.addSecs(value.intervalMinutes * 60).toString(Qt::ISODateWithMs)); advance.addBindValue(id); advance.addBindValue(value.nextAt);
        if (!advance.exec() || advance.numRowsAffected() != 1) { error_ = "定时规则被其他进程领取"; db_.rollback(); return {}; }
    }
    if (!db_.commit()) { error_ = db_.lastError().text(); return {}; }
    return runId;
}
bool Store::attachRunSession(const QString &runId, const QString &sessionId) {
    QSqlQuery q(db_); q.prepare("UPDATE schedule_runs SET session_id=? WHERE id=?"); q.addBindValue(sessionId); q.addBindValue(runId);
    if (!q.exec()) { error_ = q.lastError().text(); return false; }
    return true;
}
void Store::finishScheduleRun(const QString &runId, const QString &status) {
    QSqlQuery q(db_); q.prepare("UPDATE schedule_runs SET status=?,finished_at=? WHERE id=?");
    q.addBindValue(status); q.addBindValue(now()); q.addBindValue(runId); q.exec();
}

} // namespace wb
