#include "general_flow_dialog.hpp"
#include "theme.hpp"
#include "workflow_editor.hpp"
#include "backend_client.hpp"
#include "capability_dialog.hpp"

#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QJsonArray>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QVBoxLayout>

GeneralFlowDialog::GeneralFlowDialog(BackendClient &backend, QWidget *parent, bool embedded)
    : QDialog(parent), backend_(backend) {
    if (embedded) setWindowFlags(Qt::Widget);
    setObjectName("generalFlowDialog");
    setWindowTitle(QStringLiteral("通用执行流程 · 所有项目通用"));
    resize(1200, 720);
    auto *layout = new QVBoxLayout(this);
    auto *heading = new QLabel(QStringLiteral("通用执行流程"), this);
    heading->setStyleSheet("font-size:20px;font-weight:700;");
    layout->addWidget(heading);
    auto *note = new QLabel(QStringLiteral("这里展示所有项目共用的执行阶段、分支与循环。节点规则和资料源可配置；智能体执行链可另行配置。保存后影响后续新回合。"), this);
    note->setWordWrap(true);
    layout->addWidget(note);
    scene_ = new QGraphicsScene(this);
    view_ = new QGraphicsView(scene_, this);
    view_->setObjectName("generalFlowCanvas");
    view_->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    view_->setDragMode(QGraphicsView::ScrollHandDrag);
    layout->addWidget(view_, 1);
    detail_ = new QLabel(this);
    detail_->setObjectName("generalFlowDetail");
    detail_->setMinimumHeight(70);
    detail_->setWordWrap(true);
    layout->addWidget(detail_);
    ruleEdit_ = new QPlainTextEdit(this);
    ruleEdit_->setObjectName("generalFlowRuleEdit");
    ruleEdit_->setPlaceholderText(QStringLiteral("选择节点后编辑该节点的全局执行规则；保存后影响所有项目后续回合"));
    ruleEdit_->setMaximumHeight(85);
    ruleEdit_->setEnabled(false);
    layout->addWidget(ruleEdit_);
    auto *row = new QHBoxLayout;
    auto *zoomOut = new QPushButton(QStringLiteral("缩小"), this);
    auto *zoomIn = new QPushButton(QStringLiteral("放大"), this);
    auto *edit = new QPushButton(embedded ? QStringLiteral("配置智能体执行链 →")
                                         : QStringLiteral("配置智能体执行链"), this);
    edit->setObjectName("editGeneralAgentWorkflowButton");
    auto *saveRule = new QPushButton(QStringLiteral("保存当前节点规则"), this);
    saveRule->setObjectName("saveGeneralFlowRuleButton");
    auto *sources = new QPushButton(QStringLiteral("配置资料源与工具"), this);
    sources->setObjectName("configureCapabilitiesButton");
    auto *close = new QPushButton(QStringLiteral("关闭"), this);
    row->addWidget(zoomOut); row->addWidget(zoomIn); row->addWidget(saveRule); row->addWidget(sources); row->addWidget(edit); row->addStretch();
    if (!embedded) row->addWidget(close);
    layout->addLayout(row);
    connect(zoomOut, &QPushButton::clicked, view_, [this]() { view_->scale(0.8, 0.8); });
    connect(zoomIn, &QPushButton::clicked, view_, [this]() { view_->scale(1.25, 1.25); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(sources, &QPushButton::clicked, this, [this]() {
        CapabilityDialog dialog(backend_, this);
        dialog.exec();
        const QJsonObject reply = backend_.call("getExecutionFlow");
        if (reply.value("ok").toBool()) { definition_ = reply.value("result").toObject(); draw(ThemeManager::instance().dark()); }
    });
    connect(edit, &QPushButton::clicked, this, [this, embedded]() {
        if (embedded) { emit editAgentChainRequested(); return; }
        auto *editor = new WorkflowEditor(backend_, {}, {}, {}, this);
        editor->show();
        editor->raise();
    });
    connect(saveRule, &QPushButton::clicked, this, [this]() {
        if (selectedNodeId_.isEmpty() || selectedNodeId_.startsWith("source_")) return;
        QJsonObject updated = rules_;
        updated.insert(selectedNodeId_, ruleEdit_->toPlainText().trimmed());
        const QJsonObject reply = backend_.call("saveGeneralFlowRules", {{"rules", updated}, {"expectedRevision", revision_}});
        if (!reply.value("ok").toBool()) {
            QMessageBox::warning(this, QStringLiteral("保存失败"), reply.value("error").toString());
            return;
        }
        const QJsonObject saved = reply.value("result").toObject();
        revision_ = saved.value("revision").toInt();
        rules_ = saved.value("rules").toObject();
        descriptions_.insert(selectedNodeId_, ruleEdit_->toPlainText().trimmed());
        detail_->setText(QStringLiteral("已保存节点规则；所有项目的后续回合会读取此规则。历史回合不变。"));
    });
    connect(scene_, &QGraphicsScene::selectionChanged, this, [this]() {
        for (auto *item : scene_->selectedItems()) {
            const QString key = item->data(0).toString();
            if (descriptions_.contains(key)) {
                selectedNodeId_ = key;
                detail_->setText(descriptions_.value(key));
                ruleEdit_->setEnabled(!key.startsWith("source_"));
                ruleEdit_->setPlainText(descriptions_.value(key));
                return;
            }
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](bool dark) { draw(dark); });
    const QJsonObject response = backend_.call("getGeneralFlowRules");
    if (response.value("ok").toBool()) {
        const QJsonObject saved = response.value("result").toObject();
        revision_ = saved.value("revision").toInt();
        rules_ = saved.value("rules").toObject();
    }
    const QJsonObject flowReply = backend_.call("getExecutionFlow");
    if (flowReply.value("ok").toBool()) definition_ = flowReply.value("result").toObject();
    draw(ThemeManager::instance().dark());
}

void GeneralFlowDialog::draw(bool dark) {
    scene_->clear();
    descriptions_.clear();
    const QColor background = dark ? QColor("#17191f") : QColor("#f4f6fa");
    const QColor card = dark ? QColor("#292d38") : QColor("#ffffff");
    const QColor ink = dark ? QColor("#f4f6fc") : QColor("#182234");
    const QColor edge = dark ? QColor("#a9b9d6") : QColor("#516586");
    scene_->setBackgroundBrush(background);
    view_->setBackgroundBrush(background);
    const QJsonArray nodes = definition_.value("nodes").toArray();
    const QJsonArray edges = definition_.value("edges").toArray();
    QHash<QString, QJsonObject> nodeById;
    for (const QJsonValue &value : nodes) {
        const QJsonObject node = value.toObject();
        nodeById.insert(node.value("id").toString(), node);
    }
    descriptions_.insert("start", QStringLiteral("入口可以是用户对话或定时触发。每轮独立记录用户目标、项目上下文和运行事件。"));
    descriptions_.insert("route", QStringLiteral("确定任务目标、已有上下文、适用规则、模型连接和工作流。若缺少关键决定，走澄清分支。"));
    descriptions_.insert("ask", QStringLiteral("只有无法从项目或上下文推断的关键问题才暂停等待用户；收到回答后回到任务调查。"));
    descriptions_.insert("inspect", QStringLiteral("优先搜索、读取项目文件与现有环境。网络或下载失败时可检查本地副本、连接状况和代理，再决定下一种获授权的方法。"));
    descriptions_.insert("model", QStringLiteral("模型根据目标、历史步骤和工具结果选择下一步。没有固定模型调用次数上限；每一步都应带来进展或新信息。"));
    descriptions_.insert("tool", QStringLiteral("模型可选择只读搜索、文件编辑、命令、后台任务或向用户提问。具体工具由所选智能体权限决定。"));
    descriptions_.insert("approval", QStringLiteral("项目外访问、删除移动、效果不明的命令和并行冲突会按规则审批。拒绝后结果返回模型，不能绕过。"));
    descriptions_.insert("execute", QStringLiteral("后端执行工具，记录流式输出、退出码、变更与错误；后台任务可独立显示进度。"));
    descriptions_.insert("judge", QStringLiteral("目标完成则结束。失败但存在合理的新办法则调整后再试；重复同一失败或办法用尽时结束并解释。用户可随时中断。"));
    descriptions_.insert("finish", QStringLiteral("给出最终结果、实际尝试、验证结果、剩余阻碍和建议。成功、合理办法用尽、用户中断或不可恢复错误都可结束一轮。"));
    descriptions_.insert("retry", QStringLiteral("根据上一轮错误更改方案，例如确认网络、代理或本地资源；不能原样无限重复。随后回到调查或模型决策。"));
    for (const QJsonValue &value : definition_.value("capabilities").toObject().value("sources").toArray()) {
        const QJsonObject source = value.toObject();
        if (source.value("enabled").toBool())
            descriptions_.insert("source_" + source.value("id").toString(),
                QStringLiteral("已启用能力：%1（%2）。由模型按任务选择，后端负责验证和执行；点击“配置资料源与工具”可调整。")
                    .arg(source.value("name").toString(), source.value("kind").toString()));
    }
    for (auto it = rules_.begin(); it != rules_.end(); ++it)
        if (it.value().isString() && !it.value().toString().isEmpty()) descriptions_.insert(it.key(), it.value().toString());
    auto addNode = [&](const QJsonObject &node) {
        const qreal x = node.value("x").toDouble(), y = node.value("y").toDouble();
        auto *rect = scene_->addRect(x, y, 185, 84,
                                     QPen(edge, 1.5), QBrush(card));
        rect->setFlag(QGraphicsItem::ItemIsSelectable);
        rect->setData(0, node.value("id").toString());
        auto *text = scene_->addText(node.value("title").toString());
        text->setDefaultTextColor(ink);
        QFont font = text->font(); font.setBold(true); font.setPointSize(11); text->setFont(font);
        text->setPos(x + 12, y + 8); text->setParentItem(rect);
        auto *sub = scene_->addText(node.value("subtitle").toString());
        sub->setDefaultTextColor(edge);
        font = sub->font(); font.setPointSize(9); sub->setFont(font);
        sub->setPos(x + 12, y + 44); sub->setParentItem(rect);
    };
    auto line = [&](QPointF from, QPointF to, const QString &label = {}) {
        auto *path = scene_->addLine(QLineF(from, to), QPen(edge, 2));
        path->setZValue(-1);
        QPolygonF arrow{to, QPointF(to.x() - 9, to.y() - 5), QPointF(to.x() - 9, to.y() + 5)};
        scene_->addPolygon(arrow, QPen(edge), QBrush(edge))->setZValue(-1);
        if (!label.isEmpty()) {
            auto *caption = scene_->addText(label);
            caption->setDefaultTextColor(edge);
            caption->setPos((from.x() + to.x()) / 2 - 28, (from.y() + to.y()) / 2 - 28);
        }
    };
    for (const QJsonValue &value : edges) {
        const QJsonObject connection = value.toObject();
        const QJsonObject source = nodeById.value(connection.value("from").toString());
        const QJsonObject target = nodeById.value(connection.value("to").toString());
        if (source.isEmpty() || target.isEmpty()) continue;
        const qreal sx = source.value("x").toDouble(), sy = source.value("y").toDouble();
        const qreal tx = target.value("x").toDouble(), ty = target.value("y").toDouble();
        if (connection.value("from").toString() == "retry") {
            const qreal bottom = qMax(sy + 150, ty + 345);
            scene_->addLine(sx + 92, sy + 84, sx + 92, bottom, QPen(edge, 2))->setZValue(-1);
            scene_->addLine(sx + 92, bottom, tx + 92, bottom, QPen(edge, 2))->setZValue(-1);
            scene_->addLine(tx + 92, bottom, tx + 92, ty + 84, QPen(edge, 2))->setZValue(-1);
            continue;
        }
        line({sx + 185, sy + 42}, {tx, ty + 42}, connection.value("label").toString());
    }
    for (const QJsonValue &value : nodes) addNode(value.toObject());
    scene_->setSceneRect(scene_->itemsBoundingRect().adjusted(-30, -30, 100, 80));
    selectedNodeId_.clear();
    ruleEdit_->clear(); ruleEdit_->setEnabled(false);
    detail_->setText(QStringLiteral("点击阶段节点编辑全局规则；资料源节点在“配置资料源与工具”中调整。智能体执行链可单独配置。"));
}
