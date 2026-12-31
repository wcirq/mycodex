#include "capability_dialog.hpp"
#include "backend_client.hpp"
#include "workflow_designer.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {
struct SourceType {
    QString kind;
    QString label;
    QString purpose;
};

const QList<SourceType> sourceTypes{
    {"web_search", "联网搜索", "搜索公开网页，返回链接、摘要或搜索服务提供的结果。"},
    {"knowledge_http", "知识库", "通过 HTTP 查询已建好的文档知识库，将匹配内容交给模型。"},
    {"vector_http", "向量库", "将自然语言问题传给向量检索服务，由服务完成向量化与检索。"},
    {"database_sqlite", "SQLite 数据库", "在指定的数据库文件中只读查询，每次最多返回 100 行。"},
    {"api_http", "第三方 API", "向固定地址发送一个查询字段。GET 用查询参数，POST 用 JSON 对象。"},
    {"mcp_stdio", "MCP 工具", "通过标准输入输出启动本机 MCP 服务并调用指定工具。每项配置绑定一个工具。"},
    {"skills", "Skills", "按需读取技能目录下的「技能名/SKILL.md」。留空时使用项目中的 .workbench/skills。"},
    {"crawler", "网页抓取", "从允许的主机获取网页正文，不运行页面脚本。"},
    {"download", "下载文件", "从允许的主机下载到项目内的新文件，单个文件最大 100 MB。"},
    {"git", "Git 工具", "查看当前项目的状态、文件差异和最近提交。"}
};
const QList<QPair<QString, QString>> builtinTools{
    {"list_files", "列出当前项目的文件"},
    {"read_file", "读取项目中的文本文件"},
    {"search_code", "按关键词或正则表达式检索项目代码"},
    {"apply_patch", "替换文件内的指定片段"},
    {"write_file", "新建或完整替换项目文件"},
    {"run_command", "在项目目录执行终端命令"},
    {"start_background_job", "启动后台命令并持续报告进度"},
    {"ask_user", "暂停任务，向用户提问并等待回答"}
};

SourceType descriptor(const QString &kind) {
    for (const auto &type : sourceTypes) if (type.kind == kind) return type;
    return {kind, kind, {}};
}
QString cell(const QTableWidget *table, int row, int column) {
    const auto *item = table->item(row, column);
    return item ? item->text().trimmed() : QString();
}
void setCell(QTableWidget *table, int row, int column, const QString &text) {
    auto *item = new QTableWidgetItem(text);
    item->setToolTip(text.toHtmlEscaped());
    table->setItem(row, column, item);
}
QJsonObject objectAt(const QTableWidget *table, int row) {
    const auto *item = table->item(row, 0);
    return item ? item->data(Qt::UserRole).toJsonObject() : QJsonObject{};
}
QLabel *note(const QString &text, QWidget *parent) {
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}
QTableWidget *makeTable(QWidget *page, const QString &name, const QStringList &titles, int stretchColumn) {
    auto *table = new QTableWidget(page);
    table->setObjectName(name);
    table->setColumnCount(titles.size());
    table->setHorizontalHeaderLabels(titles);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(39);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setMinimumSectionSize(75);
    table->horizontalHeader()->setDefaultSectionSize(150);
    table->horizontalHeader()->setSectionResizeMode(stretchColumn, QHeaderView::Stretch);
    return table;
}

// Keep the editable draft local until all required fields for its type are present.
class SourceForm final : public QDialog {
public:
    SourceForm(QWidget *parent, const QJsonObject &original, const QString &preferredKind,
               const QStringList &reservedIds, const QString &usage)
        : QDialog(parent), reservedIds_(reservedIds) {
        setObjectName("capabilityForm");
        setWindowTitle(original.isEmpty() ? "添加能力" : "编辑能力");
        resize(580, 465);
        auto *root = new QVBoxLayout(this);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
        auto *kind = new QComboBox(this);
        kind->setObjectName("sourceKind");
        for (const auto &type : sourceTypes) kind->addItem(type.label, type.kind);
        kind->setCurrentIndex(qMax(0, kind->findData(original.value("kind").toString(preferredKind))));
        kind->setEnabled(original.isEmpty());
        form->addRow("类型", kind);
        auto *purpose = note({}, this);
        form->addRow("", purpose);
        auto *name = new QLineEdit(original.value("name").toString(), this);
        name->setObjectName("sourceName");
        name->setMaxLength(100);
        name->setPlaceholderText("填写便于智能体选择的名称，例如团队文档");
        form->addRow("名称", name);
        auto *id = new QLineEdit(original.value("id").toString(), this);
        id->setObjectName("sourceId");
        id->setMaxLength(64);
        id->setReadOnly(!original.isEmpty());
        id->setToolTip("工作流使用此标识引用能力，创建后固定。");
        form->addRow("标识", id);
        auto *url = new QLineEdit(original.value("url").toString(), this);
        url->setObjectName("sourceUrl");
        url->setPlaceholderText("HTTPS 地址或本机 HTTP 地址");
        form->addRow("服务地址", url);
        auto *method = new QComboBox(this);
        method->addItems({"GET", "POST"});
        method->setCurrentText(original.value("method").toString("GET"));
        form->addRow("请求方式", method);
        auto *query = new QLineEdit(original.value("queryParam").toString("q"), this);
        form->addRow("查询字段", query);
        auto *keyEnv = new QLineEdit(original.value("keyEnv").toString(), this);
        keyEnv->setPlaceholderText("可选，填环境变量名（如 TEAM_API_KEY），请勿填密钥");
        form->addRow("鉴权变量", keyEnv);
        auto *pathRow = new QWidget(this);
        auto *pathLayout = new QHBoxLayout(pathRow);
        pathLayout->setContentsMargins(0, 0, 0, 0);
        auto *path = new QLineEdit(original.value("path").toString(), pathRow);
        auto *browse = new QPushButton("浏览…", pathRow);
        pathLayout->addWidget(path, 1);
        pathLayout->addWidget(browse);
        auto *pathLabel = new QLabel(this);
        form->addRow(pathLabel, pathRow);
        connect(browse, &QPushButton::clicked, this, [this, path, kind]() {
            const QString chosen = kind->currentData().toString() == "skills"
                ? QFileDialog::getExistingDirectory(this, "选择技能目录", path->text())
                : QFileDialog::getOpenFileName(this, "选择文件", path->text());
            if (!chosen.isEmpty()) path->setText(chosen);
        });
        auto *tool = new QLineEdit(original.value("toolName").toString(), this);
        tool->setMaxLength(100);
        tool->setPlaceholderText("服务公布的工具名称");
        form->addRow("工具名", tool);
        auto *args = new QLineEdit(QString::fromUtf8(
            QJsonDocument(original.value("arguments").toArray()).toJson(QJsonDocument::Compact)), this);
        args->setPlaceholderText(R"(["server.py","--stdio"])");
        args->setToolTip("填写 JSON 字符串数组，参数将随配置保存。");
        form->addRow("启动参数 JSON", args);
        QStringList hostNames;
        for (const auto &host : original.value("hosts").toArray()) hostNames.append(host.toString());
        auto *hosts = new QLineEdit(hostNames.join(", "), this);
        hosts->setPlaceholderText("填写主机名，用逗号分隔，如 docs.example.org");
        form->addRow("允许访问", hosts);
        auto *readOnly = new QCheckBox("只读，可直接调用。取消勾选后需逐次审批", this);
        readOnly->setChecked(original.value("readOnly").toBool(false));
        form->addRow("访问权限", readOnly);
        auto *enabled = new QCheckBox("在后续回合中启用", this);
        enabled->setChecked(original.value("enabled").toBool(true));
        form->addRow("状态", enabled);
        root->addLayout(form);
        if (!usage.isEmpty()) root->addWidget(note(usage, this));
        root->addStretch();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Ok)->setText("应用到草稿");
        buttons->button(QDialogButtonBox::Cancel)->setText("取消");
        root->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        auto updateFields = [=, this]() {
            const QString type = kind->currentData().toString();
            purpose->setText(descriptor(type).purpose);
            const bool http = isHttp(type);
            const bool mcp = type == "mcp_stdio";
            form->setRowVisible(url, http);
            form->setRowVisible(method, http);
            form->setRowVisible(query, http);
            form->setRowVisible(keyEnv, http);
            form->setRowVisible(pathRow, mcp || type == "database_sqlite" || type == "skills");
            pathLabel->setText(mcp ? "启动程序" : type == "skills" ? "技能目录" : "数据库文件");
            form->setRowVisible(tool, mcp);
            form->setRowVisible(args, mcp);
            form->setRowVisible(hosts, type == "crawler" || type == "download");
            form->setRowVisible(readOnly, mcp || type == "api_http");
            if (original.isEmpty() && !id->isModified()) {
                QString candidate = type;
                for (int i = 2; reservedIds_.contains(candidate); ++i)
                    candidate = type + "_" + QString::number(i);
                id->setText(candidate);
            }
        };
        connect(kind, &QComboBox::currentIndexChanged, this, updateFields);
        updateFields();
        connect(buttons, &QDialogButtonBox::accepted, this, [=, this]() {
            const QString type = kind->currentData().toString();
            const QString identifier = id->text().trimmed();
            const auto warn = [this](const QString &error) {
                QMessageBox::warning(this, "请检查配置", error);
            };
            if (name->text().trimmed().isEmpty()) return warn("请填写能力名称。");
            if (!QRegularExpression("^[a-z][a-z0-9_-]{0,63}$").match(identifier).hasMatch())
                return warn("标识须以小写英文字母开头，仅可包含小写字母、数字、下划线和短横线。");
            if (reservedIds_.contains(identifier)) return warn("这个标识已存在，请更换。");
            QJsonObject source{{"kind", type}, {"id", identifier}, {"name", name->text().trimmed()},
                               {"enabled", enabled->isChecked()}};
            if (isHttp(type)) {
                const QUrl endpoint(url->text().trimmed());
                if (!endpoint.isValid() || endpoint.host().isEmpty()
                    || (endpoint.scheme() != "https" && !(endpoint.scheme() == "http"
                        && (endpoint.host() == "localhost" || endpoint.host() == "127.0.0.1"
                            || endpoint.host() == "::1"))))
                    return warn("请输入 HTTPS 地址或本机 HTTP 地址。");
                if (!endpoint.userInfo().isEmpty()) return warn("请移除地址中的登录信息，使用鉴权变量。");
                const QString field = query->text().trimmed();
                const QString env = keyEnv->text().trimmed();
                if (!QRegularExpression("^[A-Za-z_][A-Za-z_0-9]{0,63}$").match(field).hasMatch())
                    return warn("查询字段须为不超过 64 位的英文标识符，例如 q 或 query。");
                if (!env.isEmpty() && !QRegularExpression("^[A-Za-z_][A-Za-z_0-9]{0,99}$").match(env).hasMatch())
                    return warn("请填写有效的环境变量名。");
                source.insert("url", url->text().trimmed());
                source.insert("method", method->currentText());
                source.insert("queryParam", field);
                source.insert("keyEnv", env);
            } else if (type == "mcp_stdio" || type == "database_sqlite" || type == "skills") {
                if (type != "skills" && path->text().trimmed().isEmpty()) return warn("请填写文件路径。");
                source.insert("path", path->text().trimmed());
                if (type == "mcp_stdio") {
                    if (tool->text().trimmed().isEmpty()) return warn("请填写 MCP 工具名。");
                    const auto json = QJsonDocument::fromJson(args->text().toUtf8());
                    if (!json.isArray()) return warn("启动参数须为 JSON 字符串数组，无参数时请填 []。");
                    for (const auto &param : json.array())
                        if (!param.isString()) return warn("每个 MCP 启动参数都必须是字符串。");
                    source.insert("arguments", json.array());
                    source.insert("toolName", tool->text().trimmed());
                }
            } else if (type == "crawler" || type == "download") {
                QStringList entries = hosts->text().toLower().split(QRegularExpression("[,，\\s]+"), Qt::SkipEmptyParts);
                entries.removeDuplicates();
                if (entries.isEmpty() || entries.size() > 32) return warn("请填写 1 到 32 个主机名。");
                for (const QString &host : entries)
                    if (!QRegularExpression("^[a-z0-9.-]{1,253}$").match(host).hasMatch())
                        return warn("请只填写主机名，不含协议、端口和路径。");
                source.insert("hosts", QJsonArray::fromStringList(entries));
            }
            if (type == "mcp_stdio" || type == "api_http") source.insert("readOnly", readOnly->isChecked());
            source_ = source;
            accept();
        });
    }
    QJsonObject source() const { return source_; }
private:
    static bool isHttp(const QString &kind) {
        return kind == "web_search" || kind == "knowledge_http" || kind == "vector_http" || kind == "api_http";
    }
    QStringList reservedIds_;
    QJsonObject source_;
};
}

CapabilityDialog::CapabilityDialog(BackendClient &backend, QWidget *parent, bool fromWorkflow)
    : QDialog(parent), backend_(backend) {
    setObjectName("capabilityDialog");
    setWindowTitle("能力中心");
    resize(1060, 660);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);
    auto *heading = new QLabel("能力中心", this);
    heading->setStyleSheet("font-size:20px;font-weight:700;");
    layout->addWidget(heading);
    layout->addWidget(note("在这里连接工具和知识源，在工作流中分配给智能体。修改从下一回合生效。", this));
    auto *tabs = new QTabWidget(this);
    tabs->setObjectName("resourceTabs");
    layout->addWidget(tabs, 1);
    auto *sourcePage = new QWidget(tabs);
    auto *sourceLayout = new QVBoxLayout(sourcePage);
    auto *filters = new QHBoxLayout;
    filter_ = new QComboBox(sourcePage);
    filter_->setObjectName("capabilityFilter");
    filter_->addItem("全部类型", "all");
    for (const auto &type : sourceTypes) filter_->addItem(type.label, type.kind);
    search_ = new QLineEdit(sourcePage);
    search_->setPlaceholderText("搜索名称、类型、标识");
    search_->setClearButtonEnabled(true);
    auto *add = new QPushButton("＋ 添加能力", sourcePage);
    add->setObjectName("addCapabilityButton");
    filters->addWidget(filter_);
    filters->addWidget(search_, 1);
    filters->addWidget(add);
    sourceLayout->addLayout(filters);
    table_ = makeTable(sourcePage, "capabilityTable", {"名称", "类型", "标识", "工作流引用", "状态"}, 3);
    table_->setColumnWidth(0, 225);
    table_->setColumnWidth(4, 90);
    sourceLayout->addWidget(table_, 1);
    detail_ = note({}, sourcePage);
    detail_->setMinimumHeight(55);
    sourceLayout->addWidget(detail_);
    auto *actions = new QHBoxLayout;
    edit_ = new QPushButton("编辑", sourcePage);
    toggle_ = new QPushButton("启用 / 停用", sourcePage);
    remove_ = new QPushButton("删除所选", sourcePage);
    summary_ = new QLabel(sourcePage);
    actions->addWidget(edit_);
    actions->addWidget(toggle_);
    actions->addWidget(remove_);
    actions->addStretch();
    actions->addWidget(summary_);
    sourceLayout->addLayout(actions);
    tabs->addTab(sourcePage, "知识库、MCP、Skills 与工具");

    auto *builtinPage = new QWidget(tabs);
    auto *builtinLayout = new QVBoxLayout(builtinPage);
    builtinLayout->addWidget(note("勾选要提供给工作流的内置工具。智能体还可以进一步限制范围，文件写入和命令执行会遵循审批设置。", builtinPage));
    builtins_ = makeTable(builtinPage, "builtinToolsTable", {"工具标识", "用途", "启用", "工作流引用"}, 1);
    builtins_->setColumnWidth(0, 200);
    builtins_->setColumnWidth(2, 80);
    builtins_->setColumnWidth(3, 235);
    for (const auto &[name, purpose] : builtinTools) {
        const int row = builtins_->rowCount();
        builtins_->insertRow(row);
        setCell(builtins_, row, 0, name);
        setCell(builtins_, row, 1, purpose);
        auto *item = new QTableWidgetItem;
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
        builtins_->setItem(row, 2, item);
    }
    builtinLayout->addWidget(builtins_, 1);
    tabs->addTab(builtinPage, "内置工具");

    auto *modelPage = new QWidget(tabs);
    auto *modelLayout = new QVBoxLayout(modelPage);
    modelLayout->addWidget(note("模型连接单独保存。停用后依赖此连接的会话和工作流需要切换到其他模型。", modelPage));
    models_ = makeTable(modelPage, "resourceModelsTable", {"名称", "模型 ID", "协议 / 平台", "状态"}, 1);
    models_->setColumnWidth(0, 200);
    models_->setColumnWidth(2, 225);
    modelLayout->addWidget(models_, 1);
    auto *modelActions = new QHBoxLayout;
    auto *newModel = new QPushButton(QStringLiteral("新增模型"), modelPage);
    auto *editModelButton = new QPushButton(QStringLiteral("编辑模型"), modelPage);
    auto *toggleModelButton = new QPushButton(QStringLiteral("启用 / 停用"), modelPage);
    auto *deleteModelButton = new QPushButton(QStringLiteral("删除模型"), modelPage);
    modelActions->addWidget(newModel); modelActions->addWidget(editModelButton);
    modelActions->addWidget(toggleModelButton); modelActions->addWidget(deleteModelButton);
    modelActions->addStretch(); modelLayout->addLayout(modelActions);
    tabs->addTab(modelPage, QStringLiteral("模型连接"));

    auto *agentPage = new QWidget(tabs);
    auto *agentLayout = new QVBoxLayout(agentPage);
    agentLayout->addWidget(note(fromWorkflow
        ? "这里展示已保存的工作流。关闭能力中心后，在工作流中调整智能体、模型和工具权限。"
        : "这里展示已保存的工作流。打开工作流可新增、编辑、排序、停用或删除智能体。", agentPage));
    agents_ = makeTable(agentPage, "resourceAgentsTable", {"智能体", "模型连接", "已分配能力（受分支限制）", "状态"}, 2);
    agents_->setColumnWidth(1, 200);
    agentLayout->addWidget(agents_, 1);
    if (!fromWorkflow) {
        auto *editAgent = new QPushButton("在工作流中编辑", agentPage);
        editAgent->setObjectName("openWorkflowButton");
        agentLayout->addWidget(editAgent, 0, Qt::AlignLeft);
        connect(editAgent, &QPushButton::clicked, this, [this]() { openWorkflow(); });
        connect(agents_, &QTableWidget::cellDoubleClicked, this, [this]() { openWorkflow(); });
    }
    tabs->addTab(agentPage, "工作流智能体");

    auto *footer = new QHBoxLayout;
    status_ = note({}, this);
    auto *refresh = new QPushButton("重新加载", this);
    save_ = new QPushButton("保存配置", this);
    save_->setObjectName("saveCapabilityButton");
    save_->setProperty("primary", true);
    auto *close = new QPushButton("关闭", this);
    footer->addWidget(status_, 1);
    footer->addWidget(refresh);
    footer->addWidget(save_);
    footer->addWidget(close);
    layout->addLayout(footer);

    connect(refresh, &QPushButton::clicked, this, [this]() { if (confirmPending()) reload(); });
    connect(save_, &QPushButton::clicked, this, [this]() { save(); });
    connect(close, &QPushButton::clicked, this, &CapabilityDialog::reject);
    connect(add, &QPushButton::clicked, this, [this]() { editSource(true); });
    connect(edit_, &QPushButton::clicked, this, [this]() { editSource(false); });
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this]() { editSource(false); });
    connect(table_, &QTableWidget::itemSelectionChanged, this, &CapabilityDialog::updateSelection);
    connect(remove_, &QPushButton::clicked, this, &CapabilityDialog::deleteSource);
    connect(toggle_, &QPushButton::clicked, this, &CapabilityDialog::toggleSource);
    connect(filter_, &QComboBox::currentIndexChanged, this, &CapabilityDialog::applyFilter);
    connect(search_, &QLineEdit::textChanged, this, &CapabilityDialog::applyFilter);
    connect(builtins_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (item->column() == 2) updateStatus();
    });
    connect(newModel, &QPushButton::clicked, this, [this]() { editModel(true); });
    connect(editModelButton, &QPushButton::clicked, this, [this]() { editModel(false); });
    connect(toggleModelButton, &QPushButton::clicked, this, [this]() { toggleModel(); });
    connect(deleteModelButton, &QPushButton::clicked, this, [this]() { deleteModel(); });
    connect(models_, &QTableWidget::cellDoubleClicked, this, [this]() { editModel(false); });
    connect(tabs, &QTabWidget::currentChanged, this, [this](int tab) {
        if (tab == 2) refreshModels();
        if (tab == 3) refreshAgents();
    });
    auto updateModelActions = [=, this]() {
        const bool selected = models_->currentRow() >= 0;
        editModelButton->setEnabled(selected);
        toggleModelButton->setEnabled(selected);
        deleteModelButton->setEnabled(selected);
    };
    connect(models_, &QTableWidget::currentCellChanged, this, updateModelActions);
    updateModelActions();
    updateSelection();
    updateStatus();
    reload();
}

bool CapabilityDialog::reload() {
    const QJsonObject reply = backend_.call("getCapabilityConfig");
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, "加载能力配置失败", reply.value("error").toString());
        return false;
    }
    const QJsonObject config = reply.value("result").toObject();
    revision_ = config.value("revision").toInt();
    table_->setRowCount(0);
    for (const auto &source : config.value("sources").toArray()) setSource(table_->rowCount(), source.toObject());
    const QSignalBlocker guard(builtins_);
    const auto settings = config.value("builtinTools").toObject();
    for (int row = 0; row < builtins_->rowCount(); ++row)
        builtins_->item(row, 2)->setCheckState(settings.value(cell(builtins_, row, 0)).toBool(true) ? Qt::Checked : Qt::Unchecked);
    baseline_ = draft();
    applyFilter();
    updateStatus();
    refreshModels();
    refreshAgents();
    return true;
}

QJsonObject CapabilityDialog::draft() const {
    QJsonArray sources;
    for (int row = 0; row < table_->rowCount(); ++row) sources.append(objectAt(table_, row));
    QJsonObject settings;
    for (int row = 0; row < builtins_->rowCount(); ++row)
        settings.insert(cell(builtins_, row, 0), builtins_->item(row, 2)->checkState() == Qt::Checked);
    return {{"sources", sources}, {"builtinTools", settings}};
}
void CapabilityDialog::updateStatus() {
    save_->setEnabled(revision_ >= 0 && draft() != baseline_);
    status_->setText(revision_ < 0 ? "配置未加载，请重新加载。"
        : save_->isEnabled() ? "能力与内置工具有未保存的修改" : QString("能力版本 %1 · 已同步").arg(revision_));
}
bool CapabilityDialog::save() {
    if (!save_->isEnabled()) return true;
    const auto config = draft();
    const auto reply = backend_.call("saveCapabilityConfig", {{"config", config}, {"expectedRevision", revision_}});
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, "保存能力配置失败", reply.value("error").toString());
        return false;
    }
    baseline_ = config;
    revision_ = reply.value("result").toObject().value("revision").toInt();
    updateStatus();
    refreshAgents();
    return true;
}
bool CapabilityDialog::confirmPending() {
    if (!save_->isEnabled()) return true;
    QMessageBox box(QMessageBox::Question, "未保存的能力配置", "要保存对能力和内置工具的修改吗？",
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    box.button(QMessageBox::Save)->setText("保存");
    box.button(QMessageBox::Discard)->setText("放弃修改");
    box.button(QMessageBox::Cancel)->setText("取消");
    box.setDefaultButton(QMessageBox::Save);
    const int action = box.exec();
    return action == QMessageBox::Discard || (action == QMessageBox::Save && save());
}
void CapabilityDialog::reject() {
    if (confirmPending()) QDialog::reject();
}

void CapabilityDialog::setSource(int row, const QJsonObject &source) {
    const QSignalBlocker guard(table_);
    if (row == table_->rowCount()) table_->insertRow(row);
    setCell(table_, row, 0, source.value("name").toString());
    table_->item(row, 0)->setData(Qt::UserRole, source);
    setCell(table_, row, 1, descriptor(source.value("kind").toString()).label);
    const QString id = source.value("id").toString();
    setCell(table_, row, 2, id);
    const auto uses = references("source_" + id, true);
    setCell(table_, row, 3, uses.isEmpty() ? "无" : uses.join("、"));
    setCell(table_, row, 4, source.value("enabled").toBool() ? "已启用" : "已停用");
}

int CapabilityDialog::selectedSource() const {
    const int row = table_->currentRow();
    return row < 0 || table_->isRowHidden(row) || !table_->item(row, 0)
        || !table_->item(row, 0)->isSelected() ? -1 : row;
}

void CapabilityDialog::editSource(bool create) {
    if (revision_ < 0) return;
    const int row = create ? table_->rowCount() : selectedSource();
    if (row < 0) return;
    const auto source = create ? QJsonObject{} : objectAt(table_, row);
    QStringList otherIds;
    for (int i = 0; i < table_->rowCount(); ++i)
        if (row != i) otherIds.append(cell(table_, i, 2));
    const auto refs = create ? QStringList{} : references("source_" + cell(table_, row, 2), true);
    SourceForm form(this, source, filter_->currentData().toString(), otherIds,
                    refs.isEmpty() ? QString() : "已保存工作流中的引用 · " + refs.join("、").left(120));
    if (form.exec() != QDialog::Accepted) return;
    setSource(row, form.source());
    applyFilter();
    if (table_->isRowHidden(row)) {
        filter_->setCurrentIndex(0);
        search_->clear();
    }
    table_->selectRow(row);
    table_->scrollToItem(table_->item(row, 0));
    updateStatus();
}
void CapabilityDialog::toggleSource() {
    const int row = selectedSource();
    if (row < 0) return;
    auto source = objectAt(table_, row);
    source.insert("enabled", !source.value("enabled").toBool());
    setSource(row, source);
    table_->selectRow(row);
    applyFilter();
    updateStatus();
}
void CapabilityDialog::deleteSource() {
    const int row = selectedSource();
    if (row < 0) return;
    const QString id = cell(table_, row, 2);
    refreshAgents();
    if (workflow_.isEmpty()) {
        QMessageBox::warning(this, "无法检查工作流引用", "请重新加载配置后再试。");
        return;
    }
    const QStringList used = references("source_" + id, false);
    if (!used.isEmpty()) {
        QMessageBox::information(this, "工作流仍在引用此能力",
            "请先在工作流中解除以下引用，也可以保留配置并停用此能力。\n\n" + used.join("、"));
        return;
    }
    if (QMessageBox::question(this, "移除能力", "移除「" + cell(table_, row, 0)
        + "」的配置？原始文件和外部服务将保留。", QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    table_->removeRow(row);
    applyFilter();
    updateStatus();
}
void CapabilityDialog::applyFilter() {
    const QString kind = filter_->currentData().toString();
    const QString needle = search_->text().trimmed();
    int shown = 0;
    int first = -1;
    for (int row = 0; row < table_->rowCount(); ++row) {
        const bool matches = (kind == "all" || objectAt(table_, row).value("kind") == kind)
            && (needle.isEmpty() || (cell(table_, row, 0) + " " + cell(table_, row, 1) + " " + cell(table_, row, 2))
                .contains(needle, Qt::CaseInsensitive));
        table_->setRowHidden(row, !matches);
        if (!matches) continue;
        if (first == -1) first = row;
        ++shown;
    }
    summary_->setText(QString("显示 %1 / %2 项").arg(shown).arg(table_->rowCount()));
    if (selectedSource() < 0) {
        table_->clearSelection();
        if (first >= 0) table_->selectRow(first);
    }
    updateSelection();
}
void CapabilityDialog::updateSelection() {
    const int row = selectedSource();
    edit_->setEnabled(row >= 0);
    toggle_->setEnabled(row >= 0);
    remove_->setEnabled(row >= 0);
    if (row < 0) {
        detail_->setText("没有匹配的能力。可切换类型、清空搜索条件或添加能力。");
        toggle_->setText("启用 / 停用");
        return;
    }
    const auto source = objectAt(table_, row);
    const bool enabled = source.value("enabled").toBool();
    toggle_->setText(enabled ? "停用" : "启用");
    QString purpose = descriptor(source.value("kind").toString()).purpose;
    if (source.contains("readOnly") && (source.value("kind") == "api_http" || source.value("kind") == "mcp_stdio"))
        purpose += source.value("readOnly").toBool() ? " 允许只读调用。" : " 每次调用前需要审批。";
    const auto used = references("source_" + cell(table_, row, 2), true);
    if (!used.isEmpty()) {
        const QString users = used.join("、");
        purpose += "\n工作流引用 · " + (users.size() > 100 ? users.left(100) + "…" : users);
    }
    if (!enabled) purpose += "  此能力已停用。";
    detail_->setText(purpose);
}

void CapabilityDialog::refreshModels() {
    models_->setRowCount(0);
    const QJsonObject reply = backend_.call("providers");
    if (!reply.value("ok").toBool()) {
        status_->setText("加载模型失败 · " + reply.value("error").toString());
        return;
    }
    for (const QJsonValue &value : reply.value("result").toArray()) {
        const QJsonObject model = value.toObject();
        const int row = models_->rowCount(); models_->insertRow(row);
        setCell(models_, row, 0, model.value("name").toString());
        models_->item(row, 0)->setData(Qt::UserRole, model);
        setCell(models_, row, 1, model.value("model").toString());
        setCell(models_, row, 2, model.value("kind").toString() + " / " + model.value("platformId").toString());
        setCell(models_, row, 3, model.value("enabled").toBool(true) ? QStringLiteral("已启用") : QStringLiteral("已停用"));
    }
    if (models_->rowCount() > 0) models_->selectRow(0);
}
void CapabilityDialog::editModel(bool create) {
    QJsonObject existing;
    if (!create && models_->currentRow() >= 0)
        existing = models_->item(models_->currentRow(), 0)->data(Qt::UserRole).toJsonObject();
    if (!create && existing.isEmpty()) return;
    QDialog dialog(this); dialog.setWindowTitle(create ? QStringLiteral("新增模型连接") : QStringLiteral("编辑模型连接"));
    dialog.resize(520, 560);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    auto *name = new QLineEdit(existing.value("name").toString(), &dialog);
    auto *kind = new QComboBox(&dialog); kind->addItems({"openai", "anthropic", "ollama"});
    kind->setCurrentText(existing.value("kind").toString("openai"));
    auto *url = new QLineEdit(existing.value("url").toString(), &dialog);
    auto *model = new QLineEdit(existing.value("model").toString(), &dialog);
    auto *platform = new QLineEdit(existing.value("platformId").toString("custom"), &dialog);
    auto *credential = new QLineEdit(existing.value("credentialRef").toString(), &dialog);
    auto *keyEnv = new QLineEdit(existing.value("keyEnv").toString(), &dialog);
    auto *key = new QLineEdit(&dialog); key->setEchoMode(QLineEdit::Password);
    key->setPlaceholderText("保存在系统凭据库，留空保留原密钥");
    auto *image = new QCheckBox(QStringLiteral("图片输入"), &dialog);
    auto *video = new QCheckBox(QStringLiteral("视频输入"), &dialog);
    image->setChecked(existing.value("modalities").toArray().contains("image"));
    video->setChecked(existing.value("modalities").toArray().contains("video"));
    auto *enabled = new QCheckBox(QStringLiteral("启用"), &dialog);
    enabled->setChecked(existing.value("enabled").toBool(true));
    form->addRow(QStringLiteral("名称"), name); form->addRow(QStringLiteral("协议"), kind);
    form->addRow(QStringLiteral("API 地址"), url); form->addRow(QStringLiteral("模型 ID"), model);
    form->addRow(QStringLiteral("平台"), platform); form->addRow(QStringLiteral("共享密钥槽"), credential);
    form->addRow(QStringLiteral("密钥环境变量"), keyEnv); form->addRow(QStringLiteral("新 API 密钥"), key);
    form->addRow(QStringLiteral("图片"), image); form->addRow(QStringLiteral("视频"), video);
    form->addRow(QStringLiteral("状态"), enabled); layout->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setText("保存模型");
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QString savedId = existing.value("id").toString();
    bool saved = false;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        QJsonArray modalities{"text"};
        if (image->isChecked()) modalities.append("image");
        if (video->isChecked()) modalities.append("video");
        const QJsonObject item{{"id", savedId}, {"name", name->text().trimmed()},
            {"kind", kind->currentText()}, {"url", url->text().trimmed()}, {"model", model->text().trimmed()},
            {"platformId", platform->text().trimmed()}, {"credentialRef", credential->text().trimmed()},
            {"keyEnv", keyEnv->text().trimmed()}, {"modalities", modalities}, {"enabled", enabled->isChecked()}};
        const QJsonObject reply = backend_.call("saveProvider", {{"provider", item}});
        if (!reply.value("ok").toBool()) {
            QMessageBox::warning(&dialog, QStringLiteral("模型配置无效"), reply.value("error").toString()); return;
        }
        saved = true;
        savedId = reply.value("result").toString();
        if (!key->text().isEmpty()) {
            const QJsonObject keyReply = backend_.call("setProviderKey",
                {{"providerId", reply.value("result")}, {"key", key->text()}, {"persist", true}});
            if (!keyReply.value("ok").toBool()) {
                QMessageBox::warning(&dialog, "模型已保存，密钥保存失败", keyReply.value("error").toString()); return;
            }
        }
        dialog.accept();
    });
    dialog.exec();
    if (saved) refreshModels();
}
void CapabilityDialog::toggleModel() {
    const int row = models_->currentRow(); if (row < 0) return;
    const QJsonObject item = models_->item(row, 0)->data(Qt::UserRole).toJsonObject();
    const QJsonObject reply = backend_.call("setProviderEnabled",
        {{"providerId", item.value("id")}, {"enabled", !item.value("enabled").toBool(true)}});
    if (!reply.value("ok").toBool()) QMessageBox::warning(this, QStringLiteral("状态修改失败"), reply.value("error").toString());
    else refreshModels();
}
void CapabilityDialog::deleteModel() {
    const int row = models_->currentRow(); if (row < 0) return;
    const QJsonObject item = models_->item(row, 0)->data(Qt::UserRole).toJsonObject();
    if (QMessageBox::question(this, QStringLiteral("删除模型连接"),
        QStringLiteral("删除“%1”的配置？已保存的共享密钥槽不会自动清除。")
            .arg(item.value("name").toString())) != QMessageBox::Yes) return;
    const QJsonObject reply = backend_.call("deleteProvider", {{"providerId", item.value("id")}});
    if (!reply.value("ok").toBool()) QMessageBox::warning(this, QStringLiteral("删除失败"), reply.value("error").toString());
    else refreshModels();
}

QStringList CapabilityDialog::references(const QString &tool, bool includeInherited) const {
    QStringList result;
    auto append = [&](const QJsonObject &owner, const QString &prefix) {
        const bool inherit = includeInherited && owner.value("type") == "agent"
            && owner.value("tools").toBool() && !owner.contains("capabilityIds");
        if (!inherit && !owner.value("capabilityIds").toArray().contains(tool)) return;
        QString label = prefix + owner.value("name").toString("其他请求");
        if (inherit) label += "（继承）";
        if (!owner.value("enabled").toBool(true)) label += "（停用）";
        result.append(label);
    };
    for (const auto &node : workflow_.value("nodes").toArray()) append(node.toObject(), "");
    for (const auto &route : workflow_.value("routes").toArray()) append(route.toObject(), "分支 · ");
    append(workflow_.value("fallback").toObject(), "分支 · ");
    return result;
}

void CapabilityDialog::refreshAgents() {
    agents_->setRowCount(0);
    const auto reply = backend_.call("getGlobalWorkflow");
    workflow_ = reply.value("result").toObject();
    if (!reply.value("ok").toBool()) {
        status_->setText("加载工作流失败 · " + reply.value("error").toString());
        return;
    }
    for (int row = 0; row < table_->rowCount(); ++row) {
        const auto users = references("source_" + cell(table_, row, 2), true);
        setCell(table_, row, 3, users.isEmpty() ? "无" : users.join("、"));
    }
    for (int row = 0; row < builtins_->rowCount(); ++row) {
        const auto users = references(cell(builtins_, row, 0), true);
        setCell(builtins_, row, 3, users.isEmpty() ? "无" : users.join("、"));
    }
    updateSelection();
    QHash<QString, QString> modelNames;
    for (int row = 0; row < models_->rowCount(); ++row) {
        const auto model = objectAt(models_, row);
        modelNames.insert(model.value("id").toString(), model.value("name").toString()
            + (model.value("enabled").toBool(true) ? "" : "（停用）"));
    }
    QHash<QString, QString> tools;
    const auto settings = baseline_.value("builtinTools").toObject();
    for (const auto &tool : builtinTools)
        tools.insert(tool.first, settings.value(tool.first).toBool(true) ? tool.first : tool.first + "（停用）");
    for (const auto &value : baseline_.value("sources").toArray()) {
        const auto source = value.toObject();
        tools.insert("source_" + source.value("id").toString(), source.value("name").toString()
            + (source.value("enabled").toBool() ? "" : "（停用）"));
    }
    for (const auto &value : workflow_.value("nodes").toArray()) {
        const auto agent = value.toObject();
        if (agent.value("type") != "agent") continue;
        const int row = agents_->rowCount();
        agents_->insertRow(row);
        setCell(agents_, row, 0, agent.value("name").toString());
        agents_->item(row, 0)->setData(Qt::UserRole, agent.value("id").toString());
        const auto provider = agent.value("providerId").toString();
        setCell(agents_, row, 1, provider.isEmpty() ? "继承会话模型" : modelNames.value(provider, provider));
        QStringList configured;
        for (const auto &id : agent.value("capabilityIds").toArray())
            configured.append(tools.value(id.toString(), id.toString() + "（不可用）"));
        setCell(agents_, row, 2, !agent.value("tools").toBool() ? "工具已关闭"
            : !agent.contains("capabilityIds") ? "继承分支允许的全部能力"
            : configured.isEmpty() ? "未分配能力" : configured.join("、"));
        setCell(agents_, row, 3, agent.value("enabled").toBool(true) ? "已启用" : "已停用");
    }
    if (agents_->rowCount() > 0) agents_->selectRow(0);
}

void CapabilityDialog::openWorkflow() {
    const auto *current = agents_->item(agents_->currentRow(), 0);
    const QString id = current ? current->data(Qt::UserRole).toString() : QString();
    if (!confirmPending()) return;
    WorkflowDesigner designer(backend_, this, id);
    designer.exec();
    reload();
}
