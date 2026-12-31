#include "capability_dialog.hpp"
#include "backend_client.hpp"
#include "workflow_editor.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
QString cell(QTableWidget *table, int row, int column) {
    auto *item = table->item(row, column);
    return item ? item->text().trimmed() : QString();
}
void setCell(QTableWidget *table, int row, int column, const QString &text) {
    table->setItem(row, column, new QTableWidgetItem(text));
}
}

CapabilityDialog::CapabilityDialog(BackendClient &backend, QWidget *parent)
    : QDialog(parent), backend_(backend) {
    setObjectName("capabilityDialog");
    setWindowTitle(QStringLiteral("能力中心 · 模型、智能体、知识与工具"));
    resize(1350, 620);
    auto *layout = new QVBoxLayout(this);
    auto *note = new QLabel(QStringLiteral("在这里管理可复用资源；通用流程和智能体可引用已启用的能力。修改影响后续新回合，历史记录保留原配置。密钥保存在系统凭据库或环境变量，不写入资料源配置。"), this);
    note->setWordWrap(true); layout->addWidget(note);
    auto *tabs = new QTabWidget(this);
    tabs->setObjectName("resourceTabs");
    layout->addWidget(tabs, 1);
    auto *sourcePage = new QWidget(tabs);
    auto *sourceLayout = new QVBoxLayout(sourcePage);
    auto *filterRow = new QHBoxLayout;
    filterRow->addWidget(new QLabel(QStringLiteral("资源类型"), sourcePage));
    filter_ = new QComboBox(sourcePage);
    filter_->setObjectName("capabilityFilter");
    filter_->addItem(QStringLiteral("全部"), "all");
    filter_->addItem(QStringLiteral("搜索引擎"), "web_search");
    filter_->addItem(QStringLiteral("知识库"), "knowledge_http");
    filter_->addItem(QStringLiteral("向量库"), "vector_http");
    filter_->addItem(QStringLiteral("只读数据库"), "database_sqlite");
    filter_->addItem(QStringLiteral("网页与下载"), "web_tools");
    filter_->addItem(QStringLiteral("第三方 API"), "api");
    filter_->addItem(QStringLiteral("MCP"), "mcp_stdio");
    filter_->addItem(QStringLiteral("Skills"), "skills");
    filter_->addItem(QStringLiteral("内置 Git 工具"), "git");
    filterRow->addWidget(filter_); filterRow->addStretch(); sourceLayout->addLayout(filterRow);
    table_ = new QTableWidget(sourcePage);
    table_->setObjectName("capabilityTable");
    table_->setColumnCount(11);
    table_->setHorizontalHeaderLabels({QStringLiteral("ID"), QStringLiteral("类型"), QStringLiteral("名称"),
        QStringLiteral("URL / 路径 / 程序"), QStringLiteral("工具名 / 查询参数"),
        QStringLiteral("密钥环境变量"), QStringLiteral("允许主机（逗号分隔）"),
        QStringLiteral("只读"), QStringLiteral("启用"), QStringLiteral("启动参数 JSON"), QStringLiteral("HTTP 方法")});
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setColumnWidth(0, 110); table_->setColumnWidth(1, 135); table_->setColumnWidth(2, 145);
    table_->setColumnWidth(3, 220); table_->setColumnWidth(4, 135); table_->setColumnWidth(5, 135);
    table_->setColumnWidth(6, 180);
    sourceLayout->addWidget(table_, 1);
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(QStringLiteral("＋ 添加能力"), this);
    auto *remove = new QPushButton(QStringLiteral("删除所选"), this);
    auto *saveButton = new QPushButton(QStringLiteral("保存配置"), this);
    saveButton->setObjectName("saveCapabilityButton");
    auto *close = new QPushButton(QStringLiteral("关闭"), this);
    row->addWidget(add); row->addWidget(remove); row->addStretch(); row->addWidget(saveButton); row->addWidget(close);
    sourceLayout->addLayout(row);
    tabs->addTab(sourcePage, QStringLiteral("知识库、MCP、Skills 与工具"));
    auto *builtinPage = new QWidget(tabs);
    auto *builtinLayout = new QVBoxLayout(builtinPage);
    builtinLayout->addWidget(new QLabel(QStringLiteral("内置项目工具由后端实现。可逐项启用或停用；工具代码本身不能在资源中心删除。停用后新回合不向模型提供该工具。"), builtinPage));
    builtins_ = new QTableWidget(builtinPage); builtins_->setObjectName("builtinToolsTable");
    builtins_->setColumnCount(3);
    builtins_->setHorizontalHeaderLabels({QStringLiteral("工具名"), QStringLiteral("用途"), QStringLiteral("启用")});
    builtins_->horizontalHeader()->setStretchLastSection(true);
    const QVector<QPair<QString, QString>> builtinDefinitions{
        {"list_files", QStringLiteral("项目文件列表")}, {"read_file", QStringLiteral("读取项目文本")},
        {"search_code", QStringLiteral("检索项目代码")}, {"apply_patch", QStringLiteral("局部修改文件")},
        {"write_file", QStringLiteral("创建或替换项目文件")}, {"run_command", QStringLiteral("运行项目命令")},
        {"start_background_job", QStringLiteral("独立后台任务与进度")}, {"ask_user", QStringLiteral("向用户澄清")}};
    for (const auto &[name, purpose] : builtinDefinitions) {
        const int row = builtins_->rowCount(); builtins_->insertRow(row);
        setCell(builtins_, row, 0, name); setCell(builtins_, row, 1, purpose);
        auto *item = new QTableWidgetItem;
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked); builtins_->setItem(row, 2, item);
    }
    builtinLayout->addWidget(builtins_, 1);
    tabs->addTab(builtinPage, QStringLiteral("内置工具"));
    auto *modelPage = new QWidget(tabs);
    auto *modelLayout = new QVBoxLayout(modelPage);
    modelLayout->addWidget(new QLabel(QStringLiteral("模型连接可供会话和智能体复用。停用后不能启动新任务；已引用的连接删除前需先解除引用。"), modelPage));
    models_ = new QTableWidget(modelPage); models_->setObjectName("resourceModelsTable");
    models_->setColumnCount(4);
    models_->setHorizontalHeaderLabels({QStringLiteral("名称"), QStringLiteral("模型 ID"), QStringLiteral("协议 / 平台"), QStringLiteral("状态")});
    models_->horizontalHeader()->setStretchLastSection(true);
    models_->setSelectionBehavior(QAbstractItemView::SelectRows);
    models_->setEditTriggers(QAbstractItemView::NoEditTriggers);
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
    agentLayout->addWidget(new QLabel(QStringLiteral("通用智能体在执行链中新增、编辑、排序或删除；此处可查看与启停。项目自定义执行链可在项目流程中查看。"), agentPage));
    agents_ = new QTableWidget(agentPage); agents_->setObjectName("resourceAgentsTable");
    agents_->setColumnCount(4);
    agents_->setHorizontalHeaderLabels({QStringLiteral("智能体"), QStringLiteral("模型连接"), QStringLiteral("工具权限"), QStringLiteral("状态")});
    agents_->horizontalHeader()->setStretchLastSection(true);
    agents_->setSelectionBehavior(QAbstractItemView::SelectRows);
    agents_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    agentLayout->addWidget(agents_, 1);
    auto *agentActions = new QHBoxLayout;
    auto *editAgentsButton = new QPushButton(QStringLiteral("新增 / 编辑 / 删除智能体"), agentPage);
    auto *toggleAgentButton = new QPushButton(QStringLiteral("启用 / 停用"), agentPage);
    agentActions->addWidget(editAgentsButton); agentActions->addWidget(toggleAgentButton);
    agentActions->addStretch(); agentLayout->addLayout(agentActions);
    tabs->addTab(agentPage, QStringLiteral("智能体"));
    connect(add, &QPushButton::clicked, this, [this]() { addSource(); });
    connect(remove, &QPushButton::clicked, this, [this]() {
        const int selected = table_->currentRow();
        if (selected >= 0) table_->removeRow(selected);
    });
    connect(saveButton, &QPushButton::clicked, this, [this]() { save(); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(filter_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { applyFilter(); });
    connect(newModel, &QPushButton::clicked, this, [this]() { editModel(true); });
    connect(editModelButton, &QPushButton::clicked, this, [this]() { editModel(false); });
    connect(toggleModelButton, &QPushButton::clicked, this, [this]() { toggleModel(); });
    connect(deleteModelButton, &QPushButton::clicked, this, [this]() { deleteModel(); });
    connect(editAgentsButton, &QPushButton::clicked, this, [this]() {
        WorkflowEditor editor(backend_, {}, {}, {}, this);
        editor.exec();
        refreshAgents();
    });
    connect(toggleAgentButton, &QPushButton::clicked, this, [this]() { toggleAgent(); });
    connect(tabs, &QTabWidget::currentChanged, this, [this](int tab) {
        if (tab == 2) refreshModels();
        if (tab == 3) refreshAgents();
    });
    const QJsonObject reply = backend_.call("getCapabilityConfig");
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, QStringLiteral("加载能力配置失败"), reply.value("error").toString());
        return;
    }
    const QJsonObject config = reply.value("result").toObject();
    revision_ = config.value("revision").toInt();
    for (const QJsonValue &value : config.value("sources").toArray()) addSource(value.toObject());
    const QJsonObject builtinSettings = config.value("builtinTools").toObject();
    for (int row = 0; row < builtins_->rowCount(); ++row)
        builtins_->item(row, 2)->setCheckState(
            builtinSettings.value(cell(builtins_, row, 0)).toBool(true) ? Qt::Checked : Qt::Unchecked);
    refreshModels(); refreshAgents();
}

void CapabilityDialog::addSource(const QJsonObject &source) {
    const int row = table_->rowCount(); table_->insertRow(row);
    QString id = source.value("id").toString();
    if (id.isEmpty()) {
        int suffix = 1;
        for (bool collision = true; collision; ++suffix) {
            id = QStringLiteral("resource_%1").arg(suffix);
            collision = false;
            for (int existing = 0; existing < row; ++existing)
                if (cell(table_, existing, 0) == id) { collision = true; break; }
        }
    }
    setCell(table_, row, 0, id);
    auto *kind = new QComboBox(table_);
    for (const QString &name : {"web_search", "knowledge_http", "vector_http", "api_http", "database_sqlite", "crawler",
                                "download", "mcp_stdio", "skills", "git"}) kind->addItem(name);
    const QString filtered = filter_ ? filter_->currentData().toString() : QString();
    kind->setCurrentText(source.value("kind").toString(filtered == "all" ? "web_search"
        : filtered == "web_tools" ? "crawler" : filtered == "api" ? "api_http" : filtered));
    table_->setCellWidget(row, 1, kind);
    connect(kind, &QComboBox::currentTextChanged, this, [this]() { applyFilter(); });
    setCell(table_, row, 2, source.value("name").toString());
    setCell(table_, row, 3, source.value("url").toString(source.value("path").toString()));
    setCell(table_, row, 4, source.value("toolName").toString(source.value("queryParam").toString()));
    setCell(table_, row, 5, source.value("keyEnv").toString());
    QStringList hosts;
    for (const QJsonValue &host : source.value("hosts").toArray()) hosts << host.toString();
    setCell(table_, row, 6, hosts.join(", "));
    for (int column : {7, 8}) {
        auto *item = new QTableWidgetItem;
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(source.value(column == 7 ? "readOnly" : "enabled").toBool(true) ? Qt::Checked : Qt::Unchecked);
        table_->setItem(row, column, item);
    }
    setCell(table_, row, 9, QString::fromUtf8(QJsonDocument(source.value("arguments").toArray()).toJson(QJsonDocument::Compact)));
    auto *method = new QComboBox(table_);
    method->addItems({"GET", "POST"});
    method->setCurrentText(source.value("method").toString("GET"));
    table_->setCellWidget(row, 10, method);
    applyFilter();
}

void CapabilityDialog::save() {
    QJsonArray sources;
    for (int row = 0; row < table_->rowCount(); ++row) {
        auto *combo = qobject_cast<QComboBox *>(table_->cellWidget(row, 1));
        const QString kind = combo ? combo->currentText() : QString();
        QJsonObject source{{"id", cell(table_, row, 0)}, {"kind", kind}, {"name", cell(table_, row, 2)},
                           {"enabled", table_->item(row, 8) && table_->item(row, 8)->checkState() == Qt::Checked},
                           {"readOnly", table_->item(row, 7) && table_->item(row, 7)->checkState() == Qt::Checked}};
        const QString endpoint = cell(table_, row, 3);
        if (kind == "web_search" || kind == "knowledge_http" || kind == "vector_http" || kind == "api_http") {
            source.insert("url", endpoint);
            source.insert("queryParam", cell(table_, row, 4).isEmpty() ? "q" : cell(table_, row, 4));
            source.insert("keyEnv", cell(table_, row, 5));
            if (auto *method = qobject_cast<QComboBox *>(table_->cellWidget(row, 10)))
                source.insert("method", method->currentText());
        } else if (kind == "database_sqlite" || kind == "skills" || kind == "mcp_stdio") {
            source.insert("path", endpoint);
            if (kind == "mcp_stdio") {
                source.insert("toolName", cell(table_, row, 4));
                const QJsonDocument args = QJsonDocument::fromJson(cell(table_, row, 9).toUtf8());
                if (!args.isArray()) {
                    QMessageBox::warning(this, QStringLiteral("启动参数无效"), QStringLiteral("第 %1 行的 MCP 启动参数须为 JSON 数组").arg(row + 1));
                    return;
                }
                source.insert("arguments", args.array());
            }
        }
        if (kind == "crawler" || kind == "download") {
            QJsonArray hosts;
            for (const QString &part : cell(table_, row, 6).split(',', Qt::SkipEmptyParts)) hosts.append(part.trimmed());
            source.insert("hosts", hosts);
        }
        sources.append(source);
    }
    QJsonObject builtinSettings;
    for (int row = 0; row < builtins_->rowCount(); ++row)
        builtinSettings.insert(cell(builtins_, row, 0), builtins_->item(row, 2)->checkState() == Qt::Checked);
    const QJsonObject reply = backend_.call("saveCapabilityConfig",
                                            {{"config", QJsonObject{{"sources", sources}, {"builtinTools", builtinSettings}}},
                                             {"expectedRevision", revision_}});
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, QStringLiteral("保存能力配置失败"), reply.value("error").toString()); return;
    }
    revision_ = reply.value("result").toObject().value("revision").toInt();
    QMessageBox::information(this, QStringLiteral("已保存"), QStringLiteral("新配置从下一轮会话任务开始生效。"));
}
void CapabilityDialog::applyFilter() {
    if (!filter_ || !table_) return;
    const QString selected = filter_->currentData().toString();
    for (int row = 0; row < table_->rowCount(); ++row) {
        auto *kind = qobject_cast<QComboBox *>(table_->cellWidget(row, 1));
        const QString value = kind ? kind->currentText() : QString();
        table_->setRowHidden(row, selected != "all" && selected != value
                             && !(selected == "web_tools" && (value == "crawler" || value == "download"))
                             && !(selected == "api" && value == "api_http"));
    }
}
void CapabilityDialog::refreshModels() {
    models_->setRowCount(0);
    const QJsonObject reply = backend_.call("providers");
    if (!reply.value("ok").toBool()) return;
    for (const QJsonValue &value : reply.value("result").toArray()) {
        const QJsonObject model = value.toObject();
        const int row = models_->rowCount(); models_->insertRow(row);
        setCell(models_, row, 0, model.value("name").toString());
        models_->item(row, 0)->setData(Qt::UserRole, model);
        setCell(models_, row, 1, model.value("model").toString());
        setCell(models_, row, 2, model.value("kind").toString() + " / " + model.value("platformId").toString());
        setCell(models_, row, 3, model.value("enabled").toBool(true) ? QStringLiteral("已启用") : QStringLiteral("已停用"));
    }
}
void CapabilityDialog::editModel(bool create) {
    QJsonObject existing;
    if (!create && models_->currentRow() >= 0)
        existing = models_->item(models_->currentRow(), 0)->data(Qt::UserRole).toJsonObject();
    if (!create && existing.isEmpty()) return;
    QDialog dialog(this); dialog.setWindowTitle(create ? QStringLiteral("新增模型连接") : QStringLiteral("编辑模型连接"));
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
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        QJsonArray modalities{"text"};
        if (image->isChecked()) modalities.append("image");
        if (video->isChecked()) modalities.append("video");
        const QJsonObject item{{"id", existing.value("id")}, {"name", name->text().trimmed()},
            {"kind", kind->currentText()}, {"url", url->text().trimmed()}, {"model", model->text().trimmed()},
            {"platformId", platform->text().trimmed()}, {"credentialRef", credential->text().trimmed()},
            {"keyEnv", keyEnv->text().trimmed()}, {"modalities", modalities}, {"enabled", enabled->isChecked()}};
        const QJsonObject reply = backend_.call("saveProvider", {{"provider", item}});
        if (!reply.value("ok").toBool()) {
            QMessageBox::warning(&dialog, QStringLiteral("模型配置无效"), reply.value("error").toString()); return;
        }
        if (!key->text().isEmpty()) {
            const QJsonObject keyReply = backend_.call("setProviderKey",
                {{"providerId", reply.value("result")}, {"key", key->text()}, {"persist", true}});
            if (!keyReply.value("ok").toBool()) {
                QMessageBox::warning(&dialog, QStringLiteral("密钥保存失败"), keyReply.value("error").toString()); return;
            }
        }
        dialog.accept();
    });
    if (dialog.exec() == QDialog::Accepted) refreshModels();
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
void CapabilityDialog::refreshAgents() {
    agents_->setRowCount(0);
    const QJsonObject reply = backend_.call("getGlobalWorkflow");
    if (!reply.value("ok").toBool()) return;
    for (const QJsonValue &value : reply.value("result").toObject().value("nodes").toArray()) {
        const QJsonObject agent = value.toObject();
        if (agent.value("type") != "agent") continue;
        const int row = agents_->rowCount(); agents_->insertRow(row);
        setCell(agents_, row, 0, agent.value("name").toString());
        agents_->item(row, 0)->setData(Qt::UserRole, agent.value("id"));
        setCell(agents_, row, 1, agent.value("providerId").toString().isEmpty()
            ? QStringLiteral("继承会话模型") : agent.value("providerId").toString());
        setCell(agents_, row, 2, agent.value("tools").toBool() ? QStringLiteral("允许") : QStringLiteral("关闭"));
        setCell(agents_, row, 3, agent.value("enabled").toBool(true) ? QStringLiteral("已启用") : QStringLiteral("已停用"));
    }
}
void CapabilityDialog::toggleAgent() {
    const int row = agents_->currentRow(); if (row < 0) return;
    const QString id = agents_->item(row, 0)->data(Qt::UserRole).toString();
    const QJsonObject reply = backend_.call("getGlobalWorkflow");
    if (!reply.value("ok").toBool()) return;
    QJsonObject definition = reply.value("result").toObject();
    QJsonArray nodes = definition.value("nodes").toArray();
    for (int i = 0; i < nodes.size(); ++i) {
        QJsonObject node = nodes.at(i).toObject();
        if (node.value("id").toString() != id) continue;
        node.insert("enabled", !node.value("enabled").toBool(true));
        nodes.replace(i, node); break;
    }
    definition.insert("nodes", nodes);
    const QJsonObject saved = backend_.call("saveGlobalWorkflow",
        {{"definition", definition}, {"expectedRevision", definition.value("revision")}});
    if (!saved.value("ok").toBool()) QMessageBox::warning(this, QStringLiteral("智能体状态修改失败"), saved.value("error").toString());
    else refreshAgents();
}
