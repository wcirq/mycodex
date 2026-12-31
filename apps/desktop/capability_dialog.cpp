#include "capability_dialog.hpp"
#include "backend_client.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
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
    setWindowTitle(QStringLiteral("通用流程 · 资料源与工具"));
    resize(1350, 620);
    auto *layout = new QVBoxLayout(this);
    auto *note = new QLabel(QStringLiteral("配置外部资料源与工具。启用后，模型可按任务选择；每轮使用启动时的配置快照。密钥只填写环境变量名，不在这里保存密钥值。抓取和下载必须列出允许的主机。"), this);
    note->setWordWrap(true); layout->addWidget(note);
    table_ = new QTableWidget(this);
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
    layout->addWidget(table_, 1);
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(QStringLiteral("＋ 添加能力"), this);
    auto *remove = new QPushButton(QStringLiteral("删除所选"), this);
    auto *saveButton = new QPushButton(QStringLiteral("保存配置"), this);
    saveButton->setObjectName("saveCapabilityButton");
    auto *close = new QPushButton(QStringLiteral("关闭"), this);
    row->addWidget(add); row->addWidget(remove); row->addStretch(); row->addWidget(saveButton); row->addWidget(close);
    layout->addLayout(row);
    connect(add, &QPushButton::clicked, this, [this]() { addSource(); });
    connect(remove, &QPushButton::clicked, this, [this]() {
        const int selected = table_->currentRow();
        if (selected >= 0) table_->removeRow(selected);
    });
    connect(saveButton, &QPushButton::clicked, this, [this]() { save(); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    const QJsonObject reply = backend_.call("getCapabilityConfig");
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, QStringLiteral("加载能力配置失败"), reply.value("error").toString());
        return;
    }
    const QJsonObject config = reply.value("result").toObject();
    revision_ = config.value("revision").toInt();
    for (const QJsonValue &value : config.value("sources").toArray()) addSource(value.toObject());
}

void CapabilityDialog::addSource(const QJsonObject &source) {
    const int row = table_->rowCount(); table_->insertRow(row);
    setCell(table_, row, 0, source.value("id").toString());
    auto *kind = new QComboBox(table_);
    for (const QString &name : {"web_search", "knowledge_http", "vector_http", "database_sqlite", "crawler",
                                "download", "mcp_stdio", "skills", "git"}) kind->addItem(name);
    kind->setCurrentText(source.value("kind").toString("web_search"));
    table_->setCellWidget(row, 1, kind);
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
        if (kind == "web_search" || kind == "knowledge_http" || kind == "vector_http") {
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
    const QJsonObject reply = backend_.call("saveCapabilityConfig",
                                            {{"config", QJsonObject{{"sources", sources}}}, {"expectedRevision", revision_}});
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, QStringLiteral("保存能力配置失败"), reply.value("error").toString()); return;
    }
    revision_ = reply.value("result").toObject().value("revision").toInt();
    QMessageBox::information(this, QStringLiteral("已保存"), QStringLiteral("新配置从下一轮会话任务开始生效。"));
}
