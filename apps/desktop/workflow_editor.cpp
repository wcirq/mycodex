#include "workflow_editor.hpp"
#include "general_flow_dialog.hpp"
#include "theme.hpp"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFont>
#include <QGuiApplication>
#include <QClipboard>
#include <QFormLayout>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTextCursor>
#include <QTextOption>
#include <QTimer>
#include <QTreeWidget>
#include <QUuid>
#include <QVBoxLayout>

#include <functional>
#include <memory>

namespace {
QString shortText(QString value, int limit = 80) {
    value.replace('\r', ' ').replace('\n', ' ');
    value = value.simplified();
    return value.size() <= limit ? value : value.left(limit) + QStringLiteral("…");
}
QString safeOutput(const QString &value) {
    int damaged = 0;
    for (const QChar ch : value) {
        if (ch == QChar::ReplacementCharacter || ch == QChar::Null
            || (ch.category() == QChar::Other_Control && ch != '\n' && ch != '\r' && ch != '\t')) ++damaged;
    }
    if (damaged >= 2 && (damaged >= 8 || damaged * 100 >= value.size()))
        return QStringLiteral("历史输出包含乱码或二进制内容，原文已隐藏。 ");
    return value.size() > 80000 ? value.left(80000) + QStringLiteral("\n[详情已截断]") : value;
}
QString readableExcerpt(const QString &value, int limit = 12000) {
    if (value.size() <= limit) return safeOutput(value);
    const int head = limit / 2;
    return safeOutput(value.left(head))
           + QStringLiteral("\n\n… 已省略 %1 字；点击「展开完整调用」查看全部 …\n\n")
                 .arg(value.size() - limit)
           + safeOutput(value.right(limit - head));
}
QString readableToolCalls(const QJsonArray &calls) {
    if (calls.isEmpty()) return QStringLiteral("无");
    QStringList lines;
    for (int index = 0; index < calls.size(); ++index) {
        const QJsonObject call = calls.at(index).toObject();
        const QJsonObject function = call.value("function").toObject();
        const QString name = function.value("name").toString(call.value("name").toString());
        const QJsonValue arguments = function.contains("arguments") ? function.value("arguments") : call.value("arguments");
        QString argumentText;
        if (arguments.isString()) {
            const QByteArray encoded = arguments.toString().toUtf8();
            const QJsonDocument parsed = QJsonDocument::fromJson(encoded);
            argumentText = parsed.isNull() ? arguments.toString() : QString::fromUtf8(parsed.toJson(QJsonDocument::Indented));
        } else if (arguments.isObject()) {
            argumentText = QString::fromUtf8(QJsonDocument(arguments.toObject()).toJson(QJsonDocument::Indented));
        } else if (arguments.isArray()) {
            argumentText = QString::fromUtf8(QJsonDocument(arguments.toArray()).toJson(QJsonDocument::Indented));
        }
        lines << QStringLiteral("%1. %2").arg(index + 1).arg(name.isEmpty() ? QStringLiteral("未命名工具") : name);
        if (!argumentText.isEmpty()) lines << argumentText;
    }
    return lines.join('\n');
}
QString latestInputHeading(const QString &role) {
    if (role == "tool") return QStringLiteral("工具结果/后续输入（tool）");
    if (role == "assistant") return QStringLiteral("模型消息/后续输入（assistant）");
    if (role == "user") return QStringLiteral("最后一条用户输入（user）");
    return QStringLiteral("本次请求最后一条输入（%1）").arg(role.isEmpty() ? QStringLiteral("角色未记录") : role);
}
QString visibleStatus(const QString &status) {
    if (status == "completed") return QStringLiteral("已完成");
    if (status == "running" || status == "inProgress") return QStringLiteral("运行中");
    if (status == "failed") return QStringLiteral("失败");
    if (status == "interrupted") return QStringLiteral("已中断");
    if (status == "waiting") return QStringLiteral("等待用户");
    if (status == "accepted") return QStringLiteral("已批准");
    if (status == "declined") return QStringLiteral("已拒绝");
    if (status == "answered") return QStringLiteral("已回答");
    return status;
}
QString itemTitle(const QString &type, const QJsonObject &data) {
    const QString name = data.value("name").toString();
    const QJsonObject args = data.value("arguments").toObject();
    if (type == "assistant") return QStringLiteral("模型回复");
    if (type == "user") return QStringLiteral("用户补充");
    if (name == "run_command") return QStringLiteral("运行命令 · ") + shortText(args.value("command").toString(), 55);
    if (name == "search_code") return QStringLiteral("搜索代码 · ") + shortText(args.value("query").toString(), 55);
    if (name == "read_file") return QStringLiteral("读取文件 · ") + shortText(args.value("path").toString(), 55);
    if (name == "apply_patch" || name == "write_file") return QStringLiteral("编辑文件 · ") + shortText(args.value("path").toString(), 55);
    if (name == "ask_user") return QStringLiteral("向用户提问");
    return name.isEmpty() ? QStringLiteral("工具操作") : name;
}
QJsonObject legacyDefinition() {
    return {{"revision", 0},
            {"nodes", QJsonArray{
                QJsonObject{{"id", "start"}, {"type", "start"}, {"name", "开始"}, {"x", 70}, {"y", 120}},
                QJsonObject{{"id", "legacy-agent"}, {"type", "agent"}, {"name", "旧版单智能体任务"},
                            {"providerId", ""}, {"prompt", ""}, {"tools", true}, {"x", 340}, {"y", 120}},
                QJsonObject{{"id", "end"}, {"type", "end"}, {"name", "完成"}, {"x", 610}, {"y", 120}}}},
            {"edges", QJsonArray{QJsonObject{{"from", "start"}, {"to", "legacy-agent"}},
                                  QJsonObject{{"from", "legacy-agent"}, {"to", "end"}}}}};
}
} // namespace

class NodeCard final : public QGraphicsRectItem {
public:
    NodeCard(QString id, QString name, QString type, QString status, bool dark,
             std::function<void(const QString &, const QPointF &)> moved,
             std::function<void(const QString &)> clicked,
             std::function<void(const QString &)> opened)
        : QGraphicsRectItem(QRectF(0, 0, 218, 104)), id_(std::move(id)), name_(std::move(name)),
          type_(std::move(type)), status_(std::move(status)), dark_(dark), moved_(std::move(moved)),
          clicked_(std::move(clicked)), opened_(std::move(opened)) {
        setFlags(ItemIsSelectable | ItemSendsGeometryChanges);
        setAcceptHoverEvents(true);
        setZValue(2);
        if (type_ == "agent") setToolTip(QStringLiteral("查看智能体内部流程"));
    }
    QString id() const { return id_; }
    void setName(const QString &name) { name_ = name; update(); }
    void setStatus(const QString &status) { status_ = status; update(); }
    void setEditable(bool editable) { setFlag(ItemIsMovable, editable); }
    void setDark(bool dark) { dark_ = dark; update(); }
protected:
    void hoverEnterEvent(QGraphicsSceneHoverEvent *event) override {
        hovered_ = true; update(); QGraphicsRectItem::hoverEnterEvent(event);
    }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override {
        hovered_ = false; update(); QGraphicsRectItem::hoverLeaveEvent(event);
    }
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override {
        if (type_ == "agent" && clicked_) clicked_(id_);
        QGraphicsRectItem::mousePressEvent(event);
    }
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override {
        if (type_ == "agent" && opened_) opened_(id_);
        QGraphicsRectItem::mouseDoubleClickEvent(event);
    }
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override {
        if (change == ItemPositionHasChanged && moved_) moved_(id_, value.toPointF());
        return QGraphicsRectItem::itemChange(change, value);
    }
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override {
        painter->setRenderHint(QPainter::Antialiasing);
        const QColor fill = type_ == "start" ? QColor(dark_ ? "#263c42" : "#e5f3ef")
                            : type_ == "end" ? QColor(dark_ ? "#393340" : "#f2ebf5")
                                               : QColor(dark_ ? "#292b35" : "#f3f6fa");
        QColor accent(dark_ ? "#aebbd0" : "#52627a");
        if (status_ == "running" || status_ == "inProgress") accent = QColor(dark_ ? "#76a9ed" : "#245fa8");
        else if (status_ == "completed") accent = QColor(dark_ ? "#75c7a0" : "#187454");
        else if (status_ == "failed") accent = QColor(dark_ ? "#e68e91" : "#a83545");
        else if (status_ == "interrupted") accent = QColor(dark_ ? "#e3b56f" : "#946018");
        const QColor border = isSelected() ? QColor(dark_ ? "#c6d8ff" : "#245aaa")
                              : hovered_ ? QColor(dark_ ? "#9cb7ea" : "#6a89b7")
                                         : QColor(dark_ ? "#4a4c58" : "#b7c2d0");
        painter->setPen(QPen(border, isSelected() ? 2.2 : hovered_ ? 1.7 : 1.1));
        painter->setBrush(fill);
        painter->drawRoundedRect(rect().adjusted(1, 1, -1, -1), 12, 12);
        painter->setPen(Qt::NoPen);
        painter->setBrush(accent);
        painter->drawEllipse(QRectF(16, 18, 9, 9));
        QFont titleFont = painter->font(); titleFont.setPointSize(12); titleFont.setBold(true);
        painter->setFont(titleFont); painter->setPen(QColor(dark_ ? "#f1f1f4" : "#1d2938"));
        painter->drawText(QRectF(34, 9, 168, 35), Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(name_, Qt::ElideRight, 168));
        QFont smallFont = titleFont; smallFont.setPointSize(9); smallFont.setBold(false);
        painter->setFont(smallFont); painter->setPen(QColor(dark_ ? "#bec3ce" : "#4e5d6f"));
        const QString category = type_ == "agent" ? QStringLiteral("智能体")
                               : type_ == "start" ? QStringLiteral("用户输入") : QStringLiteral("最终回答");
        painter->drawText(QRectF(17, 48, 185, 21), category);
        painter->setPen(accent);
        const QString state = status_ == "running" || status_ == "inProgress" ? QStringLiteral("运行中")
                            : status_ == "completed" ? QStringLiteral("已完成")
                            : status_ == "failed" ? QStringLiteral("失败")
                            : status_ == "interrupted" ? QStringLiteral("已中断")
                            : status_ == "configured" ? QStringLiteral("已配置")
                            : QStringLiteral("待运行");
        painter->drawText(QRectF(17, 74, 185, 20), state);
    }
private:
    QString id_;
    QString name_;
    QString type_;
    QString status_;
    bool dark_ = true;
    bool hovered_ = false;
    std::function<void(const QString &, const QPointF &)> moved_;
    std::function<void(const QString &)> clicked_;
    std::function<void(const QString &)> opened_;
};

class FlowStepCard final : public QGraphicsRectItem {
public:
    FlowStepCard(QString id, QString kind, QString title, QString caption, QString status, bool dark)
        : QGraphicsRectItem(QRectF(0, 0, 250, 88)), id_(std::move(id)), kind_(std::move(kind)),
          title_(std::move(title)), caption_(std::move(caption)), status_(std::move(status)), dark_(dark) {
        setFlag(ItemIsSelectable);
        setAcceptHoverEvents(true);
        setZValue(2);
        setData(0, id_);
        setData(1, kind_);
        setToolTip(title_ + QStringLiteral("\n点击查看记录详情"));
    }
    QString id() const { return id_; }
    QString kind() const { return kind_; }
    void setDark(bool dark) { dark_ = dark; update(); }
protected:
    void hoverEnterEvent(QGraphicsSceneHoverEvent *event) override {
        hovered_ = true; update(); QGraphicsRectItem::hoverEnterEvent(event);
    }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override {
        hovered_ = false; update(); QGraphicsRectItem::hoverLeaveEvent(event);
    }
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override {
        painter->setRenderHint(QPainter::Antialiasing);
        const QColor fill = kind_ == "model" ? QColor(dark_ ? "#2a3144" : "#eaf0fc")
                            : kind_ == "tool" ? QColor(dark_ ? "#293a39" : "#e5f3eb")
                            : kind_ == "gate" ? QColor(dark_ ? "#40382c" : "#f9efd9")
                            : kind_ == "result" ? QColor(dark_ ? "#393340" : "#f2ebf5")
                                                : QColor(dark_ ? "#263c42" : "#e5f3ef");
        const QColor accent = status_ == "failed" || status_ == "declined" ? QColor(dark_ ? "#e68e91" : "#a83545")
                              : status_ == "running" || status_ == "waiting" ? QColor(dark_ ? "#79aef0" : "#245fa8")
                              : status_ == "completed" || status_ == "accepted" || status_ == "answered"
                                  ? QColor(dark_ ? "#75c7a0" : "#187454")
                                  : QColor(dark_ ? "#b3a8d2" : "#62549a");
        const QColor border = isSelected() ? QColor(dark_ ? "#d4e1ff" : "#245aaa")
                              : hovered_ ? QColor(dark_ ? "#9cb7ea" : "#6a89b7")
                                         : QColor(dark_ ? "#4d5260" : "#b7c2d0");
        painter->setPen(QPen(border, isSelected() ? 2.2 : hovered_ ? 1.7 : 1.1));
        painter->setBrush(fill);
        painter->drawRoundedRect(rect().adjusted(1, 1, -1, -1), 11, 11);
        painter->setPen(Qt::NoPen); painter->setBrush(accent);
        painter->drawEllipse(QRectF(15, 17, 9, 9));
        QFont titleFont = painter->font(); titleFont.setPointSize(11); titleFont.setBold(true);
        painter->setFont(titleFont); painter->setPen(QColor(dark_ ? "#f1f1f4" : "#1d2938"));
        painter->drawText(QRectF(33, 8, 205, 33), Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(title_, Qt::ElideRight, 202));
        QFont secondary = titleFont; secondary.setBold(false); secondary.setPointSize(9);
        painter->setFont(secondary); painter->setPen(QColor(dark_ ? "#bdc4d1" : "#4e5d6f"));
        painter->drawText(QRectF(16, 42, 220, 19), Qt::AlignLeft,
                          painter->fontMetrics().elidedText(caption_, Qt::ElideRight, 220));
        painter->setPen(accent);
        painter->drawText(QRectF(16, 64, 220, 18), Qt::AlignLeft, visibleStatus(status_));
    }
private:
    QString id_;
    QString kind_;
    QString title_;
    QString caption_;
    QString status_;
    bool dark_ = true;
    bool hovered_ = false;
};

WorkflowEditor::WorkflowEditor(BackendClient &backend, QString projectId, QString sessionId,
                               QString preferredTurnId, QWidget *parent)
    : QDialog(parent), backend_(backend), projectId_(std::move(projectId)), sessionId_(std::move(sessionId)) {
    setObjectName("workflowEditor");
    setWindowTitle(projectId_.isEmpty() ? QStringLiteral("通用智能体工作流 · 编辑")
                                        : QStringLiteral("对话流程图 · 实际执行记录"));
    resize(1360, 830); setMinimumSize(900, 620);
    setAttribute(Qt::WA_DeleteOnClose);

    auto *outer = new QVBoxLayout(this); outer->setContentsMargins(0, 0, 0, 0);
    auto *content = new QWidget(this);
    auto *root = new QVBoxLayout(content); root->setContentsMargins(15, 13, 15, 15); root->setSpacing(10);
    if (projectId_.isEmpty()) {
        auto *tabs = new QTabWidget(this);
        tabs->setObjectName("globalWorkflowTabs");
        auto *general = new GeneralFlowDialog(backend_, tabs, true);
        tabs->addTab(general, QStringLiteral("执行阶段与分支"));
        tabs->addTab(content, QStringLiteral("智能体执行链"));
        connect(general, &GeneralFlowDialog::editAgentChainRequested, tabs,
                [tabs]() { tabs->setCurrentIndex(1); });
        outer->addWidget(tabs);
    } else {
        outer->addWidget(content);
    }
    auto *top = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("智能体流程"), this);
    title->setStyleSheet("font-size:19px;font-weight:700;"); top->addWidget(title);
    top->addSpacing(15);
    runCombo_ = new QComboBox(this); runCombo_->setMinimumWidth(350);
    top->addWidget(runCombo_, 1);
    auto *editTemplate = new QPushButton(QStringLiteral("编辑通用流程"), this);
    editTemplate->setVisible(projectId_.isEmpty());
    top->addWidget(editTemplate);
    draftButton_ = new QPushButton(QStringLiteral("以此版本为草稿"), this);
    draftButton_->hide();
    top->addWidget(draftButton_);
    saveButton_ = new QPushButton(QStringLiteral("保存并用于后续回合"), this);
    saveButton_->setVisible(projectId_.isEmpty());
    saveButton_->setObjectName("saveWorkflowButton"); top->addWidget(saveButton_);
    root->addLayout(top);
    auto *navigation = new QHBoxLayout;
    backToWorkflowButton_ = new QPushButton(QStringLiteral("← 返回项目流程"), this);
    backToWorkflowButton_->setObjectName("backToWorkflowButton");
    backToWorkflowButton_->setVisible(false);
    navigation->addWidget(backToWorkflowButton_);
    flowBreadcrumb_ = new QLabel(this); flowBreadcrumb_->setObjectName("workflowBreadcrumb");
    navigation->addWidget(flowBreadcrumb_, 1);
    root->addLayout(navigation);
    modeLabel_ = new QLabel(this); modeLabel_->setWordWrap(true);
    root->addWidget(modeLabel_);

    auto *toolbar = new QHBoxLayout;
    addButton_ = new QPushButton(QStringLiteral("＋ 智能体"), this);
    addButton_->setObjectName("addWorkflowAgentButton");
    removeButton_ = new QPushButton(QStringLiteral("删除节点"), this);
    upButton_ = new QPushButton(QStringLiteral("前移"), this);
    downButton_ = new QPushButton(QStringLiteral("后移"), this);
    templateButton_ = new QPushButton(QStringLiteral("采用规划 → 实现 → 验证模板"), this);
    templateButton_->setObjectName("threeAgentTemplateButton");
    toolbar->addWidget(addButton_); toolbar->addWidget(removeButton_);
    toolbar->addWidget(upButton_); toolbar->addWidget(downButton_);
    toolbar->addSpacing(16); toolbar->addWidget(templateButton_);
    toolbar->addStretch();
    auto *zoomOut = new QPushButton(QStringLiteral("−"), this);
    auto *zoomIn = new QPushButton(QStringLiteral("＋"), this);
    zoomOut->setFixedWidth(35); zoomIn->setFixedWidth(35);
    toolbar->addWidget(zoomOut); toolbar->addWidget(zoomIn);
    root->addLayout(toolbar);

    auto *split = new QSplitter(Qt::Horizontal, this); split->setChildrenCollapsible(false);
    view_ = new QGraphicsView(split); view_->setObjectName("workflowCanvas");
    scene_ = new QGraphicsScene(view_); view_->setScene(scene_);
    view_->setRenderHint(QPainter::Antialiasing);
    view_->setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
    view_->setDragMode(QGraphicsView::RubberBandDrag);
    split->addWidget(view_);

    auto *inspector = new QWidget(split); inspector->setMinimumWidth(310);
    auto *right = new QVBoxLayout(inspector); right->setContentsMargins(12, 7, 4, 4); right->setSpacing(8);
    nodeTypeLabel_ = new QLabel(QStringLiteral("选择一个节点"), inspector);
    nodeTypeLabel_->setStyleSheet("font-size:15px;font-weight:650;"); right->addWidget(nodeTypeLabel_);
    openAgentFlowButton_ = new QPushButton(QStringLiteral("查看内部流程 →"), inspector);
    openAgentFlowButton_->setObjectName("openAgentFlowButton");
    right->addWidget(openAgentFlowButton_);
    configPanel_ = new QWidget(inspector);
    auto *configLayout = new QVBoxLayout(configPanel_);
    configLayout->setContentsMargins(0, 0, 0, 0); configLayout->setSpacing(8);
    auto *form = new QFormLayout; form->setLabelAlignment(Qt::AlignLeft); form->setSpacing(7);
    nameEdit_ = new QLineEdit(configPanel_); nameEdit_->setMaxLength(80); form->addRow(QStringLiteral("名称"), nameEdit_);
    providerCombo_ = new QComboBox(configPanel_); form->addRow(QStringLiteral("模型连接"), providerCombo_);
    toolsCheck_ = new QCheckBox(QStringLiteral("允许文件与命令工具"), configPanel_);
    toolsCheck_->setToolTip(QStringLiteral("写入和命令仍受当前回合的审批规则约束。"));
    form->addRow(QStringLiteral("工具"), toolsCheck_);
    enabledCheck_ = new QCheckBox(QStringLiteral("启用此智能体"), configPanel_);
    form->addRow(QStringLiteral("状态"), enabledCheck_);
    capabilitiesButton_ = new QPushButton(QStringLiteral("继承全部已启用能力"), configPanel_);
    capabilitiesButton_->setObjectName("agentCapabilitiesButton");
    form->addRow(QStringLiteral("可用能力"), capabilitiesButton_);
    configLayout->addLayout(form);
    configLayout->addWidget(new QLabel(QStringLiteral("本智能体的系统指令"), configPanel_));
    promptEdit_ = new QPlainTextEdit(configPanel_); promptEdit_->setPlaceholderText(QStringLiteral("描述职责、交接要求与输出格式；上限 12000 字。"));
    promptEdit_->setMinimumHeight(130); promptEdit_->setMaximumHeight(205); configLayout->addWidget(promptEdit_);
    right->addWidget(configPanel_);
    editHelp_ = new QLabel(QStringLiteral("流程按连线顺序依次执行。每个智能体可选独立模型与系统指令；启用工具后，文件修改和命令仍按会话审批规则执行。\n\n历史回合请选择顶部的运行记录查看，保存模板只影响之后开始的回合。"), inspector);
    editHelp_->setWordWrap(true);
    right->addWidget(editHelp_);
    traceHeading_ = new QLabel(QStringLiteral("实际运行详情"), inspector);
    traceHeading_->setStyleSheet("font-size:14px;font-weight:650;"); right->addWidget(traceHeading_);
    traceStatusLabel_ = new QLabel(inspector); traceStatusLabel_->setWordWrap(true);
    steps_ = new QTreeWidget(inspector); steps_->setHeaderLabels({QStringLiteral("内部步骤"), QStringLiteral("状态")});
    steps_->setMinimumHeight(140); right->addWidget(steps_, 1);
    detail_ = new QPlainTextEdit(inspector); detail_->setReadOnly(true); detail_->setMinimumHeight(135);
    detail_->setPlaceholderText(QStringLiteral("选择步骤，查看真实模型回复、工具参数与执行结果。"));
    right->addWidget(detail_, 1);
    fullModelCallButton_ = new QPushButton(QStringLiteral("展开完整调用 →"), inspector);
    fullModelCallButton_->setObjectName("fullModelCallButton");
    fullModelCallButton_->setVisible(false);
    fullModelCallButton_->setToolTip(QStringLiteral("查看并复制完整系统提示词、实际请求、模型返回和工具调用"));
    right->addWidget(fullModelCallButton_);
    split->addWidget(inspector); split->setSizes({930, 390}); root->addWidget(split, 1);

    pollTimer_ = new QTimer(this); pollTimer_->setInterval(1200);
    connect(pollTimer_, &QTimer::timeout, this, [this]() {
        if (isVisible() && !modeTurnId_.isEmpty()) fetchTrace(false);
    });
    connect(runCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { selectRun(); });
    connect(editTemplate, &QPushButton::clicked, this, [this]() { runCombo_->setCurrentIndex(0); });
    connect(draftButton_, &QPushButton::clicked, this, [this]() { useTraceAsDraft(); });
    connect(saveButton_, &QPushButton::clicked, this, [this]() { saveDefinition(); });
    connect(addButton_, &QPushButton::clicked, this, [this]() { addAgent(); });
    connect(removeButton_, &QPushButton::clicked, this, [this]() { removeAgent(); });
    connect(upButton_, &QPushButton::clicked, this, [this]() { moveAgent(-1); });
    connect(downButton_, &QPushButton::clicked, this, [this]() { moveAgent(1); });
    connect(templateButton_, &QPushButton::clicked, this, [this]() { useThreeAgentTemplate(); });
    connect(backToWorkflowButton_, &QPushButton::clicked, this, [this]() { returnToWorkflow(); });
    connect(openAgentFlowButton_, &QPushButton::clicked, this, [this]() { openAgentFlow(selectedNodeId_); });
    connect(fullModelCallButton_, &QPushButton::clicked, this, [this]() { showModelCallDialog(); });
    connect(zoomIn, &QPushButton::clicked, this, [this]() { view_->scale(1.17, 1.17); });
    connect(zoomOut, &QPushButton::clicked, this, [this]() { view_->scale(1.0 / 1.17, 1.0 / 1.17); });
    connect(scene_, &QGraphicsScene::selectionChanged, this, [this]() {
        if (renderingCanvas_) return;
        if (!drilledAgentId_.isEmpty()) {
            QString stepId;
            for (QGraphicsItem *item : scene_->selectedItems())
                if (auto *card = dynamic_cast<FlowStepCard *>(item)) { stepId = card->id(); break; }
            if (!stepId.isEmpty()) selectedInnerStepId_ = stepId;
            renderInnerInspector();
            return;
        }
        QString id;
        for (QGraphicsItem *item : scene_->selectedItems()) {
            if (auto *card = dynamic_cast<NodeCard *>(item)) { id = card->id(); break; }
        }
        selectedNodeId_ = id; renderInspector(); updateControls();
        if (!modeTurnId_.isEmpty() && nodeById(id).value("type").toString() == "agent")
            QTimer::singleShot(0, this, [this, id]() {
                if (drilledAgentId_.isEmpty() && selectedNodeId_ == id) openAgentFlow(id);
            });
    });
    connect(nameEdit_, &QLineEdit::textEdited, this, [this](const QString &name) {
        if (updatingInspector_) return;
        updateNode(selectedNodeId_, "name", name);
        if (cards_.contains(selectedNodeId_)) cards_.value(selectedNodeId_)->setName(name);
    });
    connect(providerCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        if (!updatingInspector_) updateNode(selectedNodeId_, "providerId", providerCombo_->currentData().toString());
    });
    connect(promptEdit_, &QPlainTextEdit::textChanged, this, [this]() {
        if (!updatingInspector_) updateNode(selectedNodeId_, "prompt", promptEdit_->toPlainText());
    });
    connect(toolsCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updatingInspector_) {
            updateNode(selectedNodeId_, "tools", checked);
            capabilitiesButton_->setEnabled(checked && projectId_.isEmpty() && modeTurnId_.isEmpty());
            if (!drilledAgentId_.isEmpty() && modeTurnId_.isEmpty())
                QTimer::singleShot(0, this, [this]() { renderAgentCanvas(); });
        }
    });
    connect(enabledCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updatingInspector_) updateNode(selectedNodeId_, "enabled", checked);
    });
    connect(capabilitiesButton_, &QPushButton::clicked, this, [this]() { chooseCapabilities(); });
    connect(steps_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item) return;
        const QString id = item->data(0, Qt::UserRole).toString();
        if (id.isEmpty()) return;
        if (!drilledAgentId_.isEmpty()) {
            selectedInnerStepId_ = id;
            if (innerCards_.contains(id)) innerCards_.value(id)->setSelected(true);
            renderInnerInspector();
            return;
        }
        QJsonObject data = itemStates_.value(id);
        for (const QString key : {QStringLiteral("result"), QStringLiteral("text"), QStringLiteral("error")})
            if (data.value(key).isString()) data.insert(key, safeOutput(data.value(key).toString()));
        QString body = QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Indented));
        const QString output = itemTexts_.value(id);
        if (!output.isEmpty()) body += QStringLiteral("\n流式输出：\n") + safeOutput(output);
        detail_->setPlainText(body);
    });

    applyTheme(ThemeManager::instance().dark());
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, [this](bool dark) { applyTheme(dark); });
    loadProjectDefinition();
    loadProviders();
    loadTurns(preferredTurnId);
    pollTimer_->start();
}
void WorkflowEditor::chooseCapabilities() {
    if (!projectId_.isEmpty() || !modeTurnId_.isEmpty()) return;
    const QJsonObject agent = nodeById(selectedNodeId_);
    if (agent.value("type") != "agent") return;
    const QJsonObject config = call("getCapabilityConfig").toObject();
    if (config.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("加载能力失败"), modeLabel_->text());
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("选择智能体可用能力"));
    dialog.resize(530, 570);
    auto *layout = new QVBoxLayout(&dialog);
    auto *note = new QLabel(QStringLiteral("勾选后，该智能体只能使用所选能力；资源中心的停用设置仍会生效。修改仅影响后续回合。"), &dialog);
    note->setWordWrap(true); layout->addWidget(note);
    auto *inherit = new QCheckBox(QStringLiteral("继承全部已启用能力"), &dialog);
    inherit->setChecked(!agent.contains("capabilityIds")); layout->addWidget(inherit);
    auto *items = new QListWidget(&dialog); layout->addWidget(items, 1);
    const QJsonArray assigned = agent.value("capabilityIds").toArray();
    const QStringList builtinNames{"list_files", "read_file", "search_code", "apply_patch",
        "write_file", "run_command", "start_background_job", "ask_user"};
    const QJsonObject builtinSettings = config.value("builtinTools").toObject();
    for (const QString &name : builtinNames) {
        auto *item = new QListWidgetItem(QStringLiteral("内置 · ") + name, items);
        item->setData(Qt::UserRole, name);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(assigned.contains(name) ? Qt::Checked : Qt::Unchecked);
        if (!builtinSettings.value(name).toBool(true)) item->setText(item->text() + QStringLiteral("（已停用）"));
    }
    for (const QJsonValue &value : config.value("sources").toArray()) {
        const QJsonObject source = value.toObject();
        const QString id = "source_" + source.value("id").toString();
        auto *item = new QListWidgetItem(source.value("name").toString(id) + " · " + source.value("kind").toString(), items);
        item->setData(Qt::UserRole, id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(assigned.contains(id) ? Qt::Checked : Qt::Unchecked);
        if (!source.value("enabled").toBool(true)) item->setText(item->text() + QStringLiteral("（已停用）"));
    }
    items->setEnabled(!inherit->isChecked());
    connect(inherit, &QCheckBox::toggled, items, &QListWidget::setDisabled);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    if (inherit->isChecked()) {
        QJsonObject updated = agent;
        updated.remove("capabilityIds");
        QVector<QJsonObject> nodes = orderedNodes(definition_);
        for (QJsonObject &node : nodes) if (node.value("id") == selectedNodeId_) node = updated;
        replaceOrderedNodes(nodes);
        markDirty();
    } else {
        QJsonArray selected;
        for (int index = 0; index < items->count(); ++index)
            if (items->item(index)->checkState() == Qt::Checked)
                selected.append(items->item(index)->data(Qt::UserRole).toString());
        updateNode(selectedNodeId_, "capabilityIds", selected);
    }
    renderInspector();
}

WorkflowEditor::~WorkflowEditor() {
    if (pollTimer_) pollTimer_->stop();
    if (scene_) {
        scene_->disconnect(this);
        renderingCanvas_ = true;
        scene_->clear();
    }
}

void WorkflowEditor::applyTheme(bool dark) {
    themeDark_ = dark;
    setStyleSheet(dark ? QStringLiteral(R"(
        QDialog { background:#18191d; color:#eeeeef; font-family:'Microsoft YaHei UI','Noto Sans CJK SC'; font-size:13px; }
        QLabel { color:#d9dbe1; }
        QGraphicsView { background:#1d1e24; border:1px solid #414652; border-radius:10px; }
        QLineEdit,QComboBox,QPlainTextEdit,QTreeWidget { background:#24262e; color:#eeeef0; border:1px solid #505665; border-radius:6px; padding:5px; selection-background-color:#526a98; selection-color:#ffffff; }
        QLineEdit:disabled,QComboBox:disabled,QPlainTextEdit:disabled { color:#adb4c2; background:#24262e; }
        QComboBox QAbstractItemView { background:#24262e; color:#eeeef0; selection-background-color:#526a98; selection-color:#ffffff; }
        QPushButton { background:#30333d; color:#f0f1f4; border:1px solid #596171; border-radius:7px; padding:7px 11px; }
        QPushButton:hover { background:#414b5d; color:#ffffff; }
        QPushButton:disabled { color:#a3a9b4; background:#292c34; border-color:#3d4350; }
        QPushButton#saveWorkflowButton { background:#c9d8fb; color:#1b2231; font-weight:bold; border:0; }
        QPushButton#saveWorkflowButton:hover { background:#e1e9ff; color:#15213b; }
        QTreeWidget::item { padding:5px 2px; color:#e7ebf1; }
        QTreeWidget::item:hover { background:#354158; color:#ffffff; }
        QTreeWidget::item:selected:active { background:#506998; color:#ffffff; }
        QTreeWidget::item:selected:!active { background:#3c4a63; color:#ffffff; }
    )") : QStringLiteral(R"(
        QDialog { background:#f6f7fa; color:#1c2634; font-family:'Microsoft YaHei UI','Noto Sans CJK SC'; font-size:13px; }
        QLabel { color:#273344; }
        QGraphicsView { background:#fafbfd; border:1px solid #c9d2df; border-radius:10px; }
        QLineEdit,QComboBox,QPlainTextEdit,QTreeWidget { background:#ffffff; color:#1b2736; border:1px solid #b9c5d4; border-radius:6px; padding:5px; selection-background-color:#2f61aa; selection-color:#ffffff; }
        QLineEdit:disabled,QComboBox:disabled,QPlainTextEdit:disabled { color:#566374; background:#eef1f5; }
        QComboBox QAbstractItemView { background:#ffffff; color:#1b2736; selection-background-color:#2f61aa; selection-color:#ffffff; }
        QPushButton { background:#ffffff; color:#233249; border:1px solid #aebdce; border-radius:7px; padding:7px 11px; }
        QPushButton:hover { background:#e7eef9; color:#173c71; }
        QPushButton:disabled { color:#657181; background:#edf0f4; border-color:#ccd4df; }
        QPushButton#saveWorkflowButton { background:#285ba8; color:#ffffff; font-weight:bold; border:0; }
        QPushButton#saveWorkflowButton:hover { background:#1c4d96; color:#ffffff; }
        QTreeWidget::item { padding:5px 2px; color:#263448; }
        QTreeWidget::item:hover { background:#e4edfa; color:#153a70; }
        QTreeWidget::item:selected:active { background:#2f61aa; color:#ffffff; }
        QTreeWidget::item:selected:!active { background:#d1e0f5; color:#163d75; }
    )"));
    flowBreadcrumb_->setStyleSheet(dark ? QStringLiteral("color:#c9d7f7;font-weight:600;")
                                        : QStringLiteral("color:#22549b;font-weight:600;"));
    modeLabel_->setStyleSheet(dark ? QStringLiteral("color:#b9bfcc;") : QStringLiteral("color:#4f5e70;"));
    editHelp_->setStyleSheet(dark
        ? QStringLiteral("color:#c3c8d2;background:#252a34;border:1px solid #4b5360;border-radius:8px;padding:12px;")
        : QStringLiteral("color:#3f4e62;background:#edf2f8;border:1px solid #c6d3e2;border-radius:8px;padding:12px;"));
    traceStatusLabel_->setStyleSheet(dark ? QStringLiteral("color:#c0c7d5;")
                                           : QStringLiteral("color:#455569;"));
    scene_->setBackgroundBrush(QColor(dark ? "#1d1e24" : "#fafbfd"));
    for (NodeCard *card : cards_) card->setDark(dark);
    for (FlowStepCard *card : innerCards_) card->setDark(dark);
    for (QGraphicsPathItem *edge : edgeItems_)
        edge->setPen(QPen(QColor(dark ? "#798397" : "#8b9db4"), 2));
    for (QGraphicsItem *item : scene_->items())
        if (auto *heading = dynamic_cast<QGraphicsTextItem *>(item))
            heading->setDefaultTextColor(QColor(dark ? "#98a7c8" : "#425e85"));
    scene_->update();
}

QJsonValue WorkflowEditor::call(const QString &method, const QJsonObject &params) {
    const QJsonObject reply = backend_.call(method, params);
    if (!reply.value("ok").toBool()) {
        modeLabel_->setText(QStringLiteral("后端错误：") + reply.value("error").toString());
        return {};
    }
    return reply.value("result");
}

void WorkflowEditor::loadProjectDefinition() {
    projectDefinition_ = projectId_.isEmpty()
        ? call("getGlobalWorkflow").toObject()
        : call("getWorkflow", {{"projectId", projectId_}}).toObject();
    definition_ = projectDefinition_;
    if (definition_.isEmpty()) definition_ = legacyDefinition();
}
void WorkflowEditor::loadProviders() {
    providerCombo_->clear();
    providerCombo_->addItem(QStringLiteral("继承会话选择"), QString());
    for (const auto &value : call("providers").toArray()) {
        const QJsonObject provider = value.toObject();
        providerCombo_->addItem(provider.value("name").toString() + QStringLiteral(" · ")
                                + provider.value("model").toString()
                                + (provider.value("enabled").toBool(true) ? QString() : QStringLiteral("（已停用）")),
                                provider.value("id").toString());
    }
}
void WorkflowEditor::loadTurns(const QString &preferredTurnId) {
    turns_ = sessionId_.isEmpty() ? QJsonArray{} : call("turns", {{"sessionId", sessionId_}}).toArray();
    const QSignalBlocker blocker(runCombo_);
    runCombo_->clear();
    if (sessionId_.isEmpty()) runCombo_->addItem(QStringLiteral("通用工作流 · 可编辑"), QString());
    for (int i = turns_.size() - 1; i >= 0; --i) {
        const QJsonObject turn = turns_.at(i).toObject();
        const QString title = shortText(turn.value("prompt").toString(), 36);
        runCombo_->addItem(turn.value("startedAt").toString().left(16) + QStringLiteral(" · ")
                           + (title.isEmpty() ? QStringLiteral("任务") : title), turn.value("id").toString());
    }
    int index = preferredTurnId.isEmpty() ? 0 : runCombo_->findData(preferredTurnId);
    if (index < 0) index = 0;
    runCombo_->setCurrentIndex(index);
    selectRun();
}
QString WorkflowEditor::selectedTurnId() const { return runCombo_->currentData().toString(); }
bool WorkflowEditor::confirmDiscard() {
    if (!dirty_) return true;
    return QMessageBox::question(this, QStringLiteral("未保存的流程"),
                                 QStringLiteral("项目流程有未保存的修改。放弃这些修改？"),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
}
void WorkflowEditor::selectRun() {
    const QString nextTurn = selectedTurnId();
    if (nextTurn == modeTurnId_ && !definition_.isEmpty() && scene_->items().size() > 0) return;
    if (modeTurnId_.isEmpty() && !nextTurn.isEmpty() && !confirmDiscard()) {
        const QSignalBlocker blocker(runCombo_); runCombo_->setCurrentIndex(0); return;
    }
    if (modeTurnId_.isEmpty() && !nextTurn.isEmpty()) dirty_ = false;
    modeTurnId_ = nextTurn;
    drilledAgentId_.clear(); selectedInnerStepId_.clear(); innerCards_.clear();
    selectedNodeId_.clear();
    if (modeTurnId_.isEmpty()) {
        definition_ = projectDefinition_;
        if (definition_.isEmpty()) definition_ = legacyDefinition();
        modeLabel_->setText(projectId_.isEmpty()
            ? QStringLiteral("通用智能体工作流 · 对所有项目后续回合生效。当前支持串行智能体链；拖动或使用前后移动调整顺序。历史对话流程图保持只读。")
            : QStringLiteral("此会话暂无可回放的运行记录。对话流程图只读；请从「通用流程」编辑后续任务的智能体工作流。"));
        renderCanvas(); updateControls();
    } else {
        fetchTrace(true);
    }
}

void WorkflowEditor::fetchTrace(bool reset) {
    if (loadingTrace_ || modeTurnId_.isEmpty() || sessionId_.isEmpty()) return;
    loadingTrace_ = true;
    if (!reset) turns_ = call("turns", {{"sessionId", sessionId_}}).toArray();
    if (reset) {
        eventCursor_ = 0; traceDefinition_ = {}; hasSnapshot_ = false; agentStates_.clear(); agentItemOrder_.clear();
        agentFlowOrder_.clear(); itemStates_.clear(); itemTexts_.clear(); gateStates_.clear(); modelCallDetails_.clear();
    }
    const QJsonObject previous = traceDefinition_;
    bool received = false;
    constexpr int pageSize = 500;
    for (int page = 0; page < (reset ? 100 : 4); ++page) {
        const QJsonArray values = call("events", {{"sessionId", sessionId_},
                                                  {"turnId", modeTurnId_},
                                                  {"afterId", static_cast<double>(eventCursor_)}, {"limit", pageSize}}).toArray();
        if (values.isEmpty()) break;
        for (const auto &value : values) {
            const QJsonObject event = value.toObject();
            eventCursor_ = qMax(eventCursor_, event.value("id").toInteger());
            if (event.value("turnId").toString() == modeTurnId_) {
                consumeTraceEvent(event); received = true;
            }
        }
        if (values.size() < pageSize) break;
    }
    if (!hasSnapshot_) {
        traceDefinition_ = legacyDefinition();
        if (received) modeLabel_->setText(QStringLiteral("这轮执行于工作流功能加入前，仅记录单智能体。点击智能体查看它实际保存的内部步骤；要让后续回合使用多个智能体，请点「编辑项目流程」→「采用规划 → 实现 → 验证模板」→保存。旧历史不会被改写。"));
        else modeLabel_->setText(QStringLiteral("等待此回合的工作流事件；历史回合只读。"));
    } else {
        modeLabel_->setText(QStringLiteral("历史回合 · 只读展示实际执行路径。点击智能体进入内部流程，逐节点查看模型请求、工具和审批；模型未提供的隐藏推理不可见。"));
    }
    if (!drilledAgentId_.isEmpty() && (received || reset)) renderAgentCanvas();
    else if (reset || previous != traceDefinition_) renderCanvas();
    else {
        QString turnStatus;
        for (const auto &value : turns_) if (value.toObject().value("id").toString() == modeTurnId_) {
            turnStatus = value.toObject().value("status").toString(); break;
        }
        for (auto it = cards_.begin(); it != cards_.end(); ++it) {
            QString status = agentStates_.value(it.key()).value("status").toString();
            const QString type = nodeById(it.key()).value("type").toString();
            if (type == "start") status = "completed";
            if (type == "end" && turnStatus != "inProgress") status = turnStatus;
            it.value()->setStatus(status);
        }
    }
    if (received || reset) renderInspector();
    updateControls();
    loadingTrace_ = false;
}
void WorkflowEditor::consumeTraceEvent(const QJsonObject &event) {
    const QString type = event.value("type").toString();
    const QJsonObject data = event.value("data").toObject();
    if (type == "turn.started") {
        QJsonObject state = agentStates_.value("legacy-agent");
        state.insert("model", data.value("model"));
        state.insert("providerId", data.value("providerId"));
        state.insert("startedAt", event.value("createdAt"));
        state.insert("status", "running");
        agentStates_.insert("legacy-agent", state);
        return;
    }
    if (type == "turn.completed") {
        QJsonObject state = agentStates_.value("legacy-agent");
        state.insert("status", data.value("status"));
        state.insert("reason", data.value("reason"));
        state.insert("finishedAt", event.value("createdAt"));
        agentStates_.insert("legacy-agent", state);
        return;
    }
    if (type == "workflow.snapshot") {
        const QJsonObject snapshot = data.value("definition").toObject();
        if (!snapshot.isEmpty()) { traceDefinition_ = snapshot; hasSnapshot_ = true; }
        return;
    }
    if (type == "agent.started" || type == "agent.completed" || type == "agent.failed") {
        const QString id = data.value("agentId").toString();
        if (id.isEmpty()) return;
        QJsonObject state = agentStates_.value(id);
        for (auto it = data.begin(); it != data.end(); ++it) state.insert(it.key(), it.value());
        if (type == "agent.started") {
            state.insert("startedAt", event.value("createdAt")); state.insert("status", "running");
        } else {
            state.insert("finishedAt", event.value("createdAt"));
            if (state.value("status").toString().isEmpty()) state.insert("status", "completed");
        }
        agentStates_.insert(id, state);
        return;
    }
    if (type == "gate.requested" || type == "gate.resolved") {
        const QString itemId = data.value("itemId").toString();
        const QString key = QStringLiteral("gate:") + (itemId.isEmpty() ? QString::number(event.value("id").toInteger()) : itemId);
        const QString agentId = hasSnapshot_ ? data.value("agentId").toString("legacy-agent") : QStringLiteral("legacy-agent");
        QJsonObject state = gateStates_.value(key);
        for (auto it = data.begin(); it != data.end(); ++it) state.insert(it.key(), it.value());
        state.insert("eventId", event.value("id"));
        state.insert(type == "gate.requested" ? "requestedAt" : "resolvedAt", event.value("createdAt"));
        gateStates_.insert(key, state);
        if (!agentFlowOrder_[agentId].contains(key)) agentFlowOrder_[agentId].push_back(key);
        return;
    }
    if (type != "item.started" && type != "item.delta" && type != "item.completed") return;
    const QString itemId = data.value("itemId").toString();
    if (itemId.isEmpty()) return;
    const QString agentId = hasSnapshot_ ? data.value("agentId").toString("legacy-agent") : QStringLiteral("legacy-agent");
    if (!agentItemOrder_[agentId].contains(itemId)) agentItemOrder_[agentId].push_back(itemId);
    const QString flowKey = QStringLiteral("item:") + itemId;
    if (!agentFlowOrder_[agentId].contains(flowKey)) agentFlowOrder_[agentId].push_back(flowKey);
    QJsonObject item = itemStates_.value(itemId);
    item.insert("itemId", itemId);
    item.insert("agentId", agentId);
    item.insert("type", data.value("type"));
    if (!item.contains("startedAt")) item.insert("startedAt", event.value("createdAt"));
    if (type == "item.delta") {
        QString output = itemTexts_.value(itemId) + data.value("delta").toString();
        if (output.size() > 80000) output = output.right(80000);
        itemTexts_.insert(itemId, output);
    } else {
        for (auto it = data.begin(); it != data.end(); ++it) item.insert(it.key(), it.value());
        if (type == "item.completed") {
            item.insert("finishedAt", event.value("createdAt"));
            if (item.value("type").toString() == "assistant" && modelCallDetails_.value(itemId).isEmpty())
                modelCallDetails_.remove(itemId);
        }
    }
    itemStates_.insert(itemId, item);
    if (type == "item.completed" && gateStates_.contains(QStringLiteral("gate:") + itemId)) {
        const QString resultKey = QStringLiteral("item-result:") + itemId;
        if (!agentFlowOrder_[agentId].contains(resultKey)) agentFlowOrder_[agentId].push_back(resultKey);
    }
}

QVector<QJsonObject> WorkflowEditor::orderedNodes(const QJsonObject &definition) const {
    QHash<QString, QJsonObject> byId;
    QString start;
    for (const auto &value : definition.value("nodes").toArray()) {
        const QJsonObject node = value.toObject(); const QString id = node.value("id").toString();
        byId.insert(id, node);
        if (node.value("type").toString() == "start") start = id;
    }
    QHash<QString, QString> next;
    for (const auto &value : definition.value("edges").toArray()) {
        const QJsonObject edge = value.toObject(); next.insert(edge.value("from").toString(), edge.value("to").toString());
    }
    QVector<QJsonObject> order;
    QSet<QString> visited;
    for (QString id = start; !id.isEmpty() && byId.contains(id) && !visited.contains(id); id = next.value(id)) {
        visited.insert(id); order.push_back(byId.value(id));
    }
    if (order.size() == byId.size()) return order;
    order.clear();
    for (const auto &value : definition.value("nodes").toArray()) order.push_back(value.toObject());
    return order;
}
void WorkflowEditor::replaceOrderedNodes(const QVector<QJsonObject> &nodes) {
    QJsonArray values;
    QJsonArray edges;
    for (int i = 0; i < nodes.size(); ++i) {
        QJsonObject node = nodes[i];
        node.insert("x", 70 + i * 265); node.insert("y", 125);
        values.append(node);
        if (i + 1 < nodes.size()) edges.append(QJsonObject{{"from", node.value("id")}, {"to", nodes[i + 1].value("id")}});
    }
    definition_.insert("nodes", values); definition_.insert("edges", edges);
    markDirty(); renderCanvas();
}
QJsonObject WorkflowEditor::nodeById(const QString &id) const {
    const QJsonObject source = modeTurnId_.isEmpty() ? definition_ : traceDefinition_;
    for (const auto &value : source.value("nodes").toArray()) {
        const QJsonObject node = value.toObject();
        if (node.value("id").toString() == id) return node;
    }
    return {};
}
void WorkflowEditor::renderCanvas() {
    if (!drilledAgentId_.isEmpty()) { renderAgentCanvas(); return; }
    renderingCanvas_ = true;
    scene_->clear(); cards_.clear(); innerCards_.clear(); edgeItems_.clear();
    const bool editable = projectId_.isEmpty() && modeTurnId_.isEmpty();
    flowBreadcrumb_->setText(editable ? QStringLiteral("通用工作流 / 配置智能体")
                                      : QStringLiteral("历史回合 / 实际经过的智能体"));
    const QJsonObject source = editable ? definition_ : traceDefinition_;
    const auto nodes = orderedNodes(source);
    QString turnStatus;
    if (!editable) for (const auto &value : turns_) {
        const QJsonObject turn = value.toObject();
        if (turn.value("id").toString() == modeTurnId_) { turnStatus = turn.value("status").toString(); break; }
    }
    for (int i = 0; i < nodes.size(); ++i) {
        const QJsonObject node = nodes[i];
        const QString id = node.value("id").toString();
        const QString type = node.value("type").toString();
        QString status = editable ? QStringLiteral("configured")
                                  : agentStates_.value(id).value("status").toString();
        if (!editable && type == "start") status = "completed";
        if (!editable && type == "end" && turnStatus != "inProgress") status = turnStatus;
        auto *card = new NodeCard(id, node.value("name").toString(), type, status, themeDark_,
            [this](const QString &movedId, const QPointF &position) {
                if (renderingCanvas_ || !modeTurnId_.isEmpty()) return;
                QJsonArray values = definition_.value("nodes").toArray();
                for (int index = 0; index < values.size(); ++index) {
                    QJsonObject value = values.at(index).toObject();
                    if (value.value("id").toString() != movedId) continue;
                    value.insert("x", position.x()); value.insert("y", position.y());
                    values.replace(index, value); break;
                }
                definition_.insert("nodes", values);
                markDirty(); redrawEdges();
            },
            [this](const QString &clickedId) {
                if (!modeTurnId_.isEmpty())
                    QTimer::singleShot(0, this, [this, clickedId]() { openAgentFlow(clickedId); });
            },
            [this](const QString &openedId) {
                QTimer::singleShot(0, this, [this, openedId]() { openAgentFlow(openedId); });
            });
        card->setEditable(editable);
        if (type == "agent") card->setToolTip(editable
            ? QStringLiteral("单击选择并编辑；双击进入内部流程")
            : QStringLiteral("单击进入本轮实际内部流程"));
        card->setPos(node.value("x").toDouble(70 + i * 265), node.value("y").toDouble(125));
        scene_->addItem(card); cards_.insert(id, card);
    }
    redrawEdges();
    if (selectedNodeId_.isEmpty() || !cards_.contains(selectedNodeId_)) {
        for (const auto &node : nodes) if (node.value("type").toString() == "agent") {
            selectedNodeId_ = node.value("id").toString(); break;
        }
    }
    if (cards_.contains(selectedNodeId_)) cards_.value(selectedNodeId_)->setSelected(true);
    scene_->setSceneRect(scene_->itemsBoundingRect().adjusted(-80, -100, 130, 140));
    const QRectF visibleNodes = scene_->sceneRect();
    QTimer::singleShot(0, this, [this, visibleNodes]() {
        if (!view_ || visibleNodes.isEmpty()) return;
        view_->resetTransform();
        const qreal width = qMax<qreal>(1, view_->viewport()->width());
        const qreal height = qMax<qreal>(1, view_->viewport()->height());
        const qreal factor = qBound<qreal>(0.68, qMin(width / visibleNodes.width(),
                                                     height / visibleNodes.height()), 1.0);
        view_->scale(factor, factor);
        view_->centerOn(visibleNodes.center());
    });
    renderingCanvas_ = false;
    renderInspector(); updateControls();
}
void WorkflowEditor::openAgentFlow(const QString &agentId) {
    if (!drilledAgentId_.isEmpty() || nodeById(agentId).value("type").toString() != "agent") return;
    selectedNodeId_ = agentId;
    drilledAgentId_ = agentId;
    selectedInnerStepId_.clear();
    renderAgentCanvas();
}
void WorkflowEditor::returnToWorkflow() {
    if (drilledAgentId_.isEmpty()) return;
    drilledAgentId_.clear(); selectedInnerStepId_.clear();
    renderCanvas();
}
void WorkflowEditor::renderAgentCanvas() {
    if (drilledAgentId_.isEmpty()) return;
    const QJsonObject agent = nodeById(drilledAgentId_);
    if (agent.isEmpty()) { returnToWorkflow(); return; }
    const bool historical = !modeTurnId_.isEmpty();
    const bool preserveScroll = !innerCards_.isEmpty();
    const int oldScroll = view_->verticalScrollBar()->value();
    QVector<QJsonObject> flow;
    const auto add = [&flow](const QString &id, const QString &kind, const QString &title,
                             const QString &caption, const QString &status) {
        flow.push_back({{"id", id}, {"kind", kind}, {"title", title},
                        {"caption", caption}, {"status", status}});
    };
    add("__input", "input", historical ? QStringLiteral("本轮任务 / 交接") : QStringLiteral("接收任务"),
        historical ? QStringLiteral("按本轮记录进入智能体") : QStringLiteral("项目会话与前序智能体结论"),
        historical ? QStringLiteral("已记录") : QStringLiteral("配置预览"));
    if (historical) {
        int modelNumber = 0;
        const QStringList order = agentFlowOrder_.value(drilledAgentId_);
        const int visibleCount = qMin(order.size(), 350);
        for (int index = 0; index < visibleCount; ++index) {
            const QString key = order.at(index);
            if (key.startsWith("gate:")) {
                const QJsonObject gate = gateStates_.value(key);
                const QString kind = gate.value("kind").toString();
                add(key, "gate", kind == "question" ? QStringLiteral("用户提问") : QStringLiteral("操作审批"),
                    shortText(gate.value("target").toString(), 55), gate.value("status").toString("waiting"));
                continue;
            }
            const bool resultStep = key.startsWith("item-result:");
            if (!resultStep && !key.startsWith("item:")) continue;
            const QString itemId = resultStep ? key.mid(12) : key.mid(5);
            const QJsonObject item = itemStates_.value(itemId);
            const QString type = item.value("type").toString();
            if (type == "user" && !item.value("steer").toBool()) continue;
            const QString status = item.value("status").toString("running");
            const bool gated = gateStates_.contains(QStringLiteral("gate:") + itemId);
            if (resultStep) {
                add(QStringLiteral("result:") + itemId, "result", QStringLiteral("工具结果 · ") + itemTitle(type, item),
                    shortText(item.value("result").toString(item.value("text").toString()), 55), status);
                continue;
            }
            if (type == "assistant") {
                ++modelNumber;
                add(itemId, "model", QStringLiteral("循环 %1 · 模型调用").arg(modelNumber),
                    item.value("model").toString().isEmpty() ? QStringLiteral("读取模型流式回复")
                                                            : item.value("model").toString(), status);
            } else if (type == "user") {
                add(itemId, "input", QStringLiteral("用户补充指令"),
                    shortText(item.value("text").toString(), 55), status);
            } else {
                add(itemId, "tool", (gated ? QStringLiteral("工具请求 · ") : QString()) + itemTitle(type, item),
                    gated ? QStringLiteral("等待审批或回答后执行")
                          : type == "question" ? QStringLiteral("提问与回答") : QStringLiteral("工具调用与结果"),
                    gated ? QStringLiteral("已提出") : status);
            }
        }
        if (order.size() > visibleCount)
            add("__omitted", "input", QStringLiteral("其余 %1 步未绘制").arg(order.size() - visibleCount),
                QStringLiteral("右侧事件列表仍保留完整记录"), QStringLiteral("已截断"));
        const QJsonObject state = agentStates_.value(drilledAgentId_);
        QString status = state.value("status").toString();
        if (status.isEmpty() && drilledAgentId_ == "legacy-agent")
            for (const QJsonValue &value : turns_) if (value.toObject().value("id").toString() == modeTurnId_) {
                status = value.toObject().value("status").toString(); break;
            }
        add("__result", "result", QStringLiteral("智能体结果 / 交接"),
            status == "inProgress" || status == "running" ? QStringLiteral("等待本轮完成")
                                                         : QStringLiteral("查看输出和结束原因"),
            status.isEmpty() ? QStringLiteral("待运行") : status);
    } else {
        add("__model", "model", QStringLiteral("请求模型"),
            agent.value("providerId").toString().isEmpty() ? QStringLiteral("继承会话模型")
                                                             : QStringLiteral("使用节点模型连接"), QStringLiteral("配置预览"));
        if (agent.value("tools").toBool()) {
            add("__tool", "tool", QStringLiteral("按需调用工具"),
                QStringLiteral("搜索、读取、修改文件或运行命令"), QStringLiteral("配置预览"));
            add("__gate", "gate", QStringLiteral("按需审批 / 提问"),
                QStringLiteral("写入与命令受回合审批约束"), QStringLiteral("配置预览"));
            add("__again", "model", QStringLiteral("判断并继续循环"),
                QStringLiteral("有合理新办法时继续；完成或办法用尽时结束"), QStringLiteral("配置预览"));
        }
        add("__result", "result", QStringLiteral("交接或最终回答"),
            QStringLiteral("由实际模型回复决定内容"), QStringLiteral("配置预览"));
    }

    renderingCanvas_ = true;
    scene_->clear(); cards_.clear(); innerCards_.clear(); edgeItems_.clear();
    auto *leftHeader = scene_->addText(QStringLiteral("模型与输入"));
    leftHeader->setDefaultTextColor(QColor(themeDark_ ? "#98a7c8" : "#425e85")); leftHeader->setPos(80, 22);
    auto *rightHeader = scene_->addText(QStringLiteral("工具与审批"));
    rightHeader->setDefaultTextColor(QColor(themeDark_ ? "#98a7c8" : "#425e85")); rightHeader->setPos(468, 22);
    FlowStepCard *previous = nullptr;
    for (int index = 0; index < flow.size(); ++index) {
        const QJsonObject step = flow[index];
        const QString id = step.value("id").toString();
        const QString kind = step.value("kind").toString();
        auto *card = new FlowStepCard(id, kind, step.value("title").toString(),
                                      step.value("caption").toString(), step.value("status").toString(), themeDark_);
        const qreal x = kind == "tool" || kind == "gate" ? 460 : 74;
        card->setPos(x, 73 + index * 122);
        scene_->addItem(card);
        innerCards_.insert(id, card);
        if (previous) {
            const QPointF start = previous->scenePos() + QPointF(125, 88);
            const QPointF end = card->scenePos() + QPointF(125, 0);
            QPainterPath path(start);
            path.cubicTo(start + QPointF(0, 42), end - QPointF(0, 42), end);
            path.moveTo(end + QPointF(-6, -9)); path.lineTo(end); path.lineTo(end + QPointF(6, -9));
            auto *edge = scene_->addPath(path, QPen(QColor(themeDark_ ? "#798397" : "#8b9db4"), 2));
            edge->setZValue(-2); edgeItems_.push_back(edge);
        }
        previous = card;
    }
    if (selectedInnerStepId_.isEmpty() || !innerCards_.contains(selectedInnerStepId_))
        selectedInnerStepId_ = flow.size() > 1 ? flow.at(1).value("id").toString() : QStringLiteral("__input");
    if (innerCards_.contains(selectedInnerStepId_)) innerCards_.value(selectedInnerStepId_)->setSelected(true);
    scene_->setSceneRect(scene_->itemsBoundingRect().adjusted(-70, -45, 80, 85));
    const QRectF bounds = scene_->sceneRect();
    QTimer::singleShot(0, this, [this, bounds, oldScroll, preserveScroll]() {
        if (drilledAgentId_.isEmpty() || bounds.isEmpty()) return;
        view_->resetTransform();
        const qreal factor = qBound<qreal>(0.68,
                                         qreal(view_->viewport()->width()) / qMax<qreal>(bounds.width(), 1), 1.0);
        view_->scale(factor, factor);
        view_->centerOn(bounds.center().x(), bounds.top() + 220);
        if (preserveScroll) view_->verticalScrollBar()->setValue(oldScroll);
    });
    renderingCanvas_ = false;
    flowBreadcrumb_->setText((historical ? QStringLiteral("历史回合") : QStringLiteral("通用工作流"))
                             + QStringLiteral(" / ") + agent.value("name").toString()
                             + QStringLiteral(" / 内部流程"));
    modeLabel_->setText(historical
        ? QStringLiteral("这是本轮保存的实际步骤。模型请求、工具和审批按发生顺序绘制；点击节点查看输入、结果与用量。隐藏推理不会出现在记录中。")
        : QStringLiteral("这是节点的执行结构预览，尚非真实运行记录。返回外层可调整顺序；节点模型、提示词和工具权限可在右侧编辑，保存后仅影响后续回合。"));
    renderInspector(); updateControls();
}
void WorkflowEditor::redrawEdges() {
    for (auto *item : edgeItems_) { scene_->removeItem(item); delete item; }
    edgeItems_.clear();
    const QJsonObject source = modeTurnId_.isEmpty() ? definition_ : traceDefinition_;
    for (const auto &value : source.value("edges").toArray()) {
        const QJsonObject edge = value.toObject();
        NodeCard *from = cards_.value(edge.value("from").toString(), nullptr);
        NodeCard *to = cards_.value(edge.value("to").toString(), nullptr);
        if (!from || !to) continue;
        const QPointF start = from->pos() + QPointF(218, 52);
        const QPointF end = to->pos() + QPointF(0, 52);
        QPainterPath path(start);
        const qreal bend = qMax<qreal>(55, qAbs(end.x() - start.x()) * 0.45);
        path.cubicTo(start + QPointF(bend, 0), end - QPointF(bend, 0), end);
        path.moveTo(end + QPointF(-10, -6)); path.lineTo(end); path.lineTo(end + QPointF(-10, 6));
        auto *curve = scene_->addPath(path, QPen(QColor(themeDark_ ? "#788196" : "#8b9db4"), 2));
        curve->setZValue(-2); edgeItems_.push_back(curve);
    }
}
void WorkflowEditor::setSelectedNode(const QString &id) {
    selectedNodeId_ = id;
    if (cards_.contains(id)) cards_.value(id)->setSelected(true);
    renderInspector(); updateControls();
}
void WorkflowEditor::renderInspector() {
    updatingInspector_ = true;
    const QJsonObject node = nodeById(selectedNodeId_);
    const bool isAgent = node.value("type").toString() == "agent";
    const bool editable = projectId_.isEmpty() && modeTurnId_.isEmpty() && isAgent;
    nodeTypeLabel_->setText(node.isEmpty() ? QStringLiteral("选择一个节点")
                            : node.value("name").toString() + (isAgent ? QStringLiteral(" · 智能体") : QStringLiteral(" · 流程节点")));
    nameEdit_->setText(node.value("name").toString()); nameEdit_->setEnabled(editable);
    const QString providerId = node.value("providerId").toString();
    int providerIndex = providerCombo_->findData(providerId);
    if (providerIndex < 0 && !providerId.isEmpty()) {
        providerCombo_->addItem(QStringLiteral("原模型已不可用 · ") + providerId, providerId);
        providerIndex = providerCombo_->count() - 1;
    }
    providerCombo_->setCurrentIndex(qMax(0, providerIndex)); providerCombo_->setEnabled(editable);
    promptEdit_->setPlainText(node.value("prompt").toString()); promptEdit_->setEnabled(editable);
    toolsCheck_->setChecked(node.value("tools").toBool()); toolsCheck_->setEnabled(editable);
    enabledCheck_->setChecked(node.value("enabled").toBool(true)); enabledCheck_->setEnabled(editable);
    capabilitiesButton_->setText(node.contains("capabilityIds")
        ? QStringLiteral("指定 %1 项能力…").arg(node.value("capabilityIds").toArray().size())
        : QStringLiteral("继承全部已启用能力…"));
    capabilitiesButton_->setEnabled(editable && toolsCheck_->isChecked());
    const bool trace = !modeTurnId_.isEmpty();
    const bool inner = !drilledAgentId_.isEmpty();
    configPanel_->setVisible(!inner || !trace);
    openAgentFlowButton_->setVisible(!inner && isAgent);
    editHelp_->setVisible(!trace && !inner); traceHeading_->setVisible(trace);
    traceHeading_->setText(inner ? QStringLiteral("完整事件索引") : QStringLiteral("实际运行详情"));
    traceStatusLabel_->setVisible(trace); steps_->setVisible(trace); detail_->setVisible(trace || inner);
    fullModelCallButton_->setVisible(false);
    if (trace) renderTraceItems();
    if (inner) renderInnerInspector();
    updatingInspector_ = false;
}
void WorkflowEditor::renderInnerInspector() {
    if (drilledAgentId_.isEmpty()) return;
    fullModelCallButton_->setVisible(false);
    const QString id = selectedInnerStepId_;
    if (modeTurnId_.isEmpty()) {
        const QJsonObject agent = nodeById(drilledAgentId_);
        QString explanation;
        if (id == "__model" || id == "__again")
            explanation = QStringLiteral("结构预览：这里会按当前节点选择的模型发送上下文。模型可能直接回答，也可能要求调用工具；实际运行的请求次数由模型决定。\n\n");
        else if (id == "__tool")
            explanation = QStringLiteral("结构预览：启用工具后，模型可以搜索、读取或修改项目文件，以及运行命令。具体调用和结果只会在真实回合中出现。\n\n");
        else if (id == "__gate")
            explanation = QStringLiteral("结构预览：文件写入和命令根据会话的审批规则处理；向用户提问会等待回答。此节点并不表示每轮都会出现审批。\n\n");
        else if (id == "__result")
            explanation = QStringLiteral("结构预览：本智能体结束后输出结论，传给下一智能体或成为最终回答。\n\n");
        else explanation = QStringLiteral("结构预览：接收原任务与前序智能体交接。\n\n");
        explanation += QStringLiteral("当前节点：") + agent.value("name").toString()
                       + QStringLiteral("\n工具：") + (agent.value("tools").toBool() ? QStringLiteral("已启用") : QStringLiteral("未启用"));
        detail_->setPlainText(explanation);
        return;
    }
    const QJsonObject state = agentStates_.value(drilledAgentId_);
    if (id == "__input") {
        QString prompt;
        for (const QJsonValue &value : turns_) if (value.toObject().value("id").toString() == modeTurnId_) {
            prompt = value.toObject().value("prompt").toString(); break;
        }
        QString body = QStringLiteral("本轮用户任务：\n") + safeOutput(prompt);
        if (!state.value("handoff").toString().isEmpty())
            body += QStringLiteral("\n\n前序智能体交接：\n") + safeOutput(state.value("handoff").toString());
        detail_->setPlainText(body);
        return;
    }
    if (id == "__result") {
        QString resultText = state.value("output").toString();
        QString sourceNote;
        if (resultText.isEmpty() && !hasSnapshot_ && drilledAgentId_ == "legacy-agent") {
            const QStringList items = agentItemOrder_.value("legacy-agent");
            for (int index = items.size() - 1; index >= 0; --index) {
                const QString itemId = items.at(index);
                const QJsonObject item = itemStates_.value(itemId);
                if (item.value("type").toString() != "assistant" || !item.value("toolCalls").toArray().isEmpty()) continue;
                resultText = item.value("text").toString(itemTexts_.value(itemId));
                if (!resultText.isEmpty()) {
                    sourceNote = QStringLiteral("来源：旧回合最后一条已保存的模型回复事件。\n\n");
                    break;
                }
            }
        }
        QString body = sourceNote + QStringLiteral("运行结果：\n")
                       + (resultText.isEmpty() ? QStringLiteral("旧记录未保存最终文本。") : safeOutput(resultText));
        if (!state.value("reason").toString().isEmpty())
            body += QStringLiteral("\n\n结束原因：\n") + safeOutput(state.value("reason").toString());
        body += QStringLiteral("\n\n运行元数据：\n")
                + QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Indented));
        detail_->setPlainText(body);
        return;
    }
    if (id == "__omitted") {
        detail_->setPlainText(QStringLiteral("流程图最多绘制前 350 个步骤。右侧完整事件索引仍可打开其他步骤的实际记录。"));
        return;
    }
    const QString itemId = id.startsWith("result:") ? id.mid(7) : id;
    if (!id.startsWith("gate:") && !id.startsWith("result:")
        && itemStates_.value(itemId).value("type").toString() == "assistant") {
        renderModelCallInspector(itemId);
        return;
    }
    QJsonObject data = id.startsWith("gate:") ? gateStates_.value(id) : itemStates_.value(itemId);
    for (const QString key : {QStringLiteral("result"), QStringLiteral("text"), QStringLiteral("error"),
                              QStringLiteral("output")})
        if (data.value(key).isString()) data.insert(key, safeOutput(data.value(key).toString()));
    QStringList overview;
    if (id.startsWith("gate:")) {
        overview << (data.value("kind").toString() == "question" ? QStringLiteral("用户提问") : QStringLiteral("操作审批"));
        overview << QStringLiteral("状态：") + visibleStatus(data.value("status").toString());
        if (!data.value("target").toString().isEmpty()) overview << QStringLiteral("对象：") + safeOutput(data.value("target").toString());
        if (!data.value("scope").toString().isEmpty()) overview << QStringLiteral("授权范围：") + data.value("scope").toString();
    } else {
        overview << (id.startsWith("result:") ? QStringLiteral("执行结果")
                    : data.value("type").toString() == "assistant" ? QStringLiteral("模型调用")
                    : QStringLiteral("工具步骤：") + data.value("name").toString());
        overview << QStringLiteral("状态：") + visibleStatus(data.value("status").toString());
        if (!data.value("model").toString().isEmpty()) overview << QStringLiteral("模型：") + data.value("model").toString();
        if (data.contains("durationMs")) overview << QStringLiteral("耗时：%1 ms").arg(data.value("durationMs").toInteger());
        if (data.contains("inputTokens") || data.contains("outputTokens"))
            overview << QStringLiteral("用量：输入 %1 / 输出 %2 token")
                            .arg(data.value("inputTokens").toInteger()).arg(data.value("outputTokens").toInteger());
    }
    QString body = overview.join('\n') + QStringLiteral("\n\n保存的事件字段：\n")
                   + QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Indented));
    const QString output = itemTexts_.value(itemId);
    if (!output.isEmpty()) body += QStringLiteral("\n流式输出：\n") + safeOutput(output);
    detail_->setPlainText(body);
}
QJsonObject WorkflowEditor::modelCallDetail(const QString &itemId) {
    if (itemId.isEmpty()) return {};
    if (!modelCallDetails_.contains(itemId))
        modelCallDetails_.insert(itemId, call("modelCallDetail", {{"itemId", itemId}}).toObject());
    return modelCallDetails_.value(itemId);
}
void WorkflowEditor::renderModelCallInspector(const QString &itemId) {
    const QJsonObject item = itemStates_.value(itemId);
    const QJsonObject snapshot = modelCallDetail(itemId);
    const bool captured = !snapshot.isEmpty();
    const QString status = item.value("status").toString("running");
    QStringList lines;
    lines << QStringLiteral("【调用信息】")
          << QStringLiteral("itemId：") + itemId
          << QStringLiteral("状态：") + visibleStatus(status) + QStringLiteral("（") + status + QStringLiteral("）");
    const QString agentName = item.value("agentName").toString(nodeById(drilledAgentId_).value("name").toString());
    if (!agentName.isEmpty()) lines << QStringLiteral("智能体：") + agentName;
    const QString model = snapshot.value("model").toString(item.value("model").toString());
    if (!model.isEmpty()) lines << QStringLiteral("模型：") + model;
    const QString providerId = snapshot.value("providerId").toString(item.value("providerId").toString());
    if (!providerId.isEmpty()) lines << QStringLiteral("连接：") + providerId;
    if (!snapshot.value("providerKind").toString().isEmpty())
        lines << QStringLiteral("协议：") + snapshot.value("providerKind").toString();
    if (!snapshot.value("endpoint").toString().isEmpty())
        lines << QStringLiteral("端点：") + snapshot.value("endpoint").toString();
    if (item.contains("step")) lines << QStringLiteral("执行步：%1").arg(item.value("step").toInteger());
    if (!item.value("startedAt").toString().isEmpty())
        lines << QStringLiteral("开始：") + item.value("startedAt").toString();
    if (!item.value("finishedAt").toString().isEmpty())
        lines << QStringLiteral("结束：") + item.value("finishedAt").toString();
    if (item.contains("durationMs"))
        lines << QStringLiteral("耗时：%1 ms").arg(item.value("durationMs").toInteger());
    if (item.contains("inputTokens") || item.contains("outputTokens")) {
        lines << QStringLiteral("用量：输入 %1 / 输出 %2 token")
                     .arg(item.value("inputTokens").toInteger()).arg(item.value("outputTokens").toInteger());
        if (item.contains("usageKnown") && !item.value("usageKnown").toBool())
            lines << QStringLiteral("模型未提供准确 token 用量");
    }
    lines << QString() << QStringLiteral("【系统提示词】");
    if (!captured) lines << QStringLiteral("当时未记录系统提示词和完整请求。无法从当前项目配置还原这次调用。");
    else lines << (snapshot.value("systemPrompt").toString().isEmpty()
                       ? QStringLiteral("本次请求未提供系统提示词。")
                       : readableExcerpt(snapshot.value("systemPrompt").toString()));
    lines << QString() << QStringLiteral("【本次问题】");
    if (captured) {
        lines << (snapshot.value("turnPrompt").toString().isEmpty()
                      ? QStringLiteral("本轮原始任务为空。") : readableExcerpt(snapshot.value("turnPrompt").toString()));
        if (snapshot.value("turnPromptTruncated").toBool())
            lines << QStringLiteral("本轮任务摘要过长；这里仅保存了前段，完整内容请查看分段加载的原始请求。");
    } else {
        QString originalTask;
        for (const QJsonValue &value : turns_)
            if (value.toObject().value("id").toString() == modeTurnId_) {
                originalTask = value.toObject().value("prompt").toString(); break;
            }
        lines << QStringLiteral("来自会话记录的原始任务（非模型请求快照）：")
              << (originalTask.isEmpty() ? QStringLiteral("当时未记录。") : readableExcerpt(originalTask));
    }
    lines << QString() << QStringLiteral("【实际请求消息】");
    if (captured) {
        const QString role = snapshot.value("latestInputRole").toString();
        lines << latestInputHeading(role) + QStringLiteral("：")
              << (snapshot.value("latestInput").toString().isEmpty()
                      ? QStringLiteral("无文本内容；请查看原始请求。")
                      : readableExcerpt(snapshot.value("latestInput").toString()));
        if (snapshot.value("latestInputTruncated").toBool())
            lines << QStringLiteral("最后一条输入过长；这里仅保存了前段，完整内容请查看原始请求。");
        const qint64 totalChars = snapshot.value("requestBodyChars").toInteger();
        lines << QStringLiteral("实际发送的请求体：%1 字；点击「展开完整调用」查看原始请求%2。")
                     .arg(totalChars)
                     .arg(snapshot.value("hasMore").toBool() ? QStringLiteral("（可分段加载）") : QString());
    } else {
        lines << QStringLiteral("当时未记录完整请求消息。");
    }
    lines << QString() << QStringLiteral("【模型返回】");
    const QString answer = item.value("text").toString(itemTexts_.value(itemId));
    if (!answer.isEmpty()) lines << readableExcerpt(answer);
    else if (status == "running" || status == "inProgress") lines << QStringLiteral("正在等待模型流式输出…");
    else lines << QStringLiteral("无文本回答。可能只返回了工具调用；请查看下方工具调用。");
    if (!item.value("error").toString().isEmpty()) lines << QStringLiteral("错误：") + safeOutput(item.value("error").toString());
    lines << QString() << QStringLiteral("【工具调用】")
          << readableExcerpt(readableToolCalls(item.value("toolCalls").toArray()));
    const QString body = lines.join('\n');
    if (detail_->toPlainText() != body) {
        QScrollBar *scroll = detail_->verticalScrollBar();
        const int previous = scroll->value();
        const bool atBottom = previous >= scroll->maximum() - 2;
        detail_->setPlainText(body);
        scroll->setValue(atBottom && (status == "running" || status == "inProgress")
                             ? scroll->maximum() : previous);
    }
    fullModelCallButton_->setVisible(true);
}
void WorkflowEditor::showModelCallDialog() {
    if (modeTurnId_.isEmpty() || drilledAgentId_.isEmpty()) return;
    const QString itemId = selectedInnerStepId_;
    const QJsonObject item = itemStates_.value(itemId);
    if (item.value("type").toString() != "assistant") return;
    const QJsonObject snapshot = modelCallDetail(itemId);
    const bool captured = !snapshot.isEmpty();
    auto *dialog = new QDialog(this);
    dialog->setObjectName("modelCallDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("模型调用详情 · ") + item.value("model").toString());
    dialog->resize(1050, 720);
    dialog->setMinimumSize(680, 480);
    auto *layout = new QVBoxLayout(dialog);
    auto *heading = new QLabel(QStringLiteral("模型调用 %1 · %2 · %3")
                                   .arg(item.value("step").toInteger())
                                   .arg(snapshot.value("model").toString(item.value("model").toString()))
                                   .arg(visibleStatus(item.value("status").toString("running"))), dialog);
    heading->setStyleSheet("font-size:17px;font-weight:650;");
    layout->addWidget(heading);
    auto *summary = new QLabel(QStringLiteral("itemId：%1  ·  连接：%2  ·  协议：%3\n端点：%4")
                                   .arg(itemId,
                                        snapshot.value("providerId").toString(item.value("providerId").toString()),
                                        snapshot.value("providerKind").toString(QStringLiteral("未记录")),
                                        snapshot.value("endpoint").toString(QStringLiteral("未记录"))), dialog);
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(summary);
    auto *tabs = new QTabWidget(dialog);
    tabs->setObjectName("modelCallTabs");
    layout->addWidget(tabs, 1);
    QHash<QWidget *, QPlainTextEdit *> pageEdits;
    const auto addPage = [tabs, &pageEdits](const QString &title, const QString &objectName, const QString &content) {
        auto *page = new QWidget(tabs);
        auto *pageLayout = new QVBoxLayout(page);
        pageLayout->setContentsMargins(0, 8, 0, 0);
        auto *editor = new QPlainTextEdit(page);
        editor->setObjectName(objectName);
        editor->setReadOnly(true);
        editor->setPlainText(content);
        pageLayout->addWidget(editor);
        tabs->addTab(page, title);
        pageEdits.insert(page, editor);
        return editor;
    };
    const QString unavailable = QStringLiteral("当时未记录系统提示词和完整请求。无法从当前项目配置还原这次调用。");
    addPage(QStringLiteral("系统提示词"), QStringLiteral("modelCallSystemPrompt"),
            captured ? (snapshot.value("systemPrompt").toString().isEmpty()
                            ? QStringLiteral("本次请求未提供系统提示词。")
                            : snapshot.value("systemPrompt").toString()) : unavailable);
    QString messageContent;
    if (captured) {
        messageContent = QStringLiteral("【本次问题 · 原始用户任务】\n") + snapshot.value("turnPrompt").toString()
                         + (snapshot.value("turnPromptTruncated").toBool()
                                ? QStringLiteral("\n[内容过长，此处仅显示前段；完整内容请查看原始请求。]") : QString())
                         + QStringLiteral("\n\n【") + latestInputHeading(snapshot.value("latestInputRole").toString())
                         + QStringLiteral("】\n") + snapshot.value("latestInput").toString()
                         + (snapshot.value("latestInputTruncated").toBool()
                                ? QStringLiteral("\n[内容过长，此处仅显示前段；完整内容请查看原始请求。]") : QString())
                         + QStringLiteral("\n\n完整的消息数组和参数请查看「原始请求」页。");
    } else messageContent = unavailable;
    addPage(QStringLiteral("请求消息"), QStringLiteral("modelCallMessages"), messageContent);
    const QString answer = item.value("text").toString(itemTexts_.value(itemId));
    QString responseContent = QStringLiteral("【模型返回】\n")
                              + (answer.isEmpty() ? QStringLiteral("无文本回答或仍在等待流式输出。") : answer)
                              + QStringLiteral("\n\n【工具调用】\n") + readableToolCalls(item.value("toolCalls").toArray());
    if (!item.value("error").toString().isEmpty())
        responseContent += QStringLiteral("\n\n【错误】\n") + item.value("error").toString();
    addPage(QStringLiteral("模型返回"), QStringLiteral("modelCallResponse"), responseContent);
    auto *rawEditor = addPage(QStringLiteral("原始请求"), QStringLiteral("modelCallRequestBody"),
                              captured ? snapshot.value("requestBodyText").toString() : unavailable);
    QFont requestFont(QStringLiteral("Cascadia Code"));
    requestFont.setStyleHint(QFont::Monospace);
    requestFont.setPointSize(10);
    rawEditor->setFont(requestFont);
    rawEditor->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    rawEditor->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    auto *footer = new QHBoxLayout;
    auto *pageStatus = new QLabel(dialog);
    footer->addWidget(pageStatus, 1);
    auto *loadMore = new QPushButton(QStringLiteral("加载更多"), dialog);
    loadMore->setObjectName("modelCallLoadMoreButton");
    footer->addWidget(loadMore);
    auto *beautify = new QPushButton(QStringLiteral("美化 JSON"), dialog);
    beautify->setObjectName("modelCallBeautifyButton");
    footer->addWidget(beautify);
    auto *showRaw = new QPushButton(QStringLiteral("查看原文"), dialog);
    showRaw->setObjectName("modelCallShowRawButton");
    footer->addWidget(showRaw);
    auto *copyRaw = new QPushButton(QStringLiteral("复制原始请求"), dialog);
    copyRaw->setObjectName("modelCallCopyRawButton");
    footer->addWidget(copyRaw);
    auto *copy = new QPushButton(QStringLiteral("复制当前页"), dialog);
    copy->setObjectName("modelCallCopyButton");
    footer->addWidget(copy);
    auto *close = new QPushButton(QStringLiteral("关闭"), dialog);
    footer->addWidget(close);
    layout->addLayout(footer);
    struct PageState {
        qint64 next = 0;
        qint64 total = 0;
        bool more = false;
        bool pretty = false;
        QString raw;
    };
    auto pageState = std::make_shared<PageState>();
    pageState->next = snapshot.value("bodyNextOffset").toInteger();
    pageState->total = snapshot.value("requestBodyChars").toInteger();
    pageState->more = snapshot.value("hasMore").toBool();
    pageState->raw = captured ? snapshot.value("requestBodyText").toString() : QString();
    constexpr qsizetype maxPrettyChars = 2'000'000;
    const auto updatePageStatus = [pageState, pageStatus, loadMore, beautify, showRaw, copyRaw,
                                   captured, maxPrettyChars]() {
        loadMore->setVisible(captured && pageState->more);
        beautify->setVisible(captured);
        showRaw->setVisible(captured);
        copyRaw->setVisible(captured);
        beautify->setEnabled(captured && !pageState->more && !pageState->pretty
                            && pageState->raw.size() <= maxPrettyChars);
        beautify->setToolTip(pageState->more ? QStringLiteral("请先加载完整请求")
                                : pageState->raw.size() > maxPrettyChars
                                      ? QStringLiteral("请求超过 200 万字，暂不在界面中美化；可复制原始请求到编辑器查看。")
                                      : QStringLiteral("将完整 JSON 按层级缩进，并自动换行长文本。"));
        showRaw->setEnabled(captured && pageState->pretty);
        copyRaw->setEnabled(captured && !pageState->more);
        copyRaw->setToolTip(pageState->more ? QStringLiteral("加载完整请求后可复制原文") : QString());
        pageStatus->setText(!captured ? QStringLiteral("此旧记录没有请求快照")
                            : QStringLiteral("原始请求已加载 %1 / %2 字%3")
                                  .arg(pageState->next).arg(pageState->total)
                                  .arg(pageState->more ? QStringLiteral("，仍有后续内容")
                                       : pageState->pretty ? QStringLiteral(" · 已美化显示") : QStringLiteral(" · 原文显示")));
    };
    const auto showPrettyJson = [pageState, rawEditor, updatePageStatus, maxPrettyChars]() -> bool {
        if (pageState->more || pageState->raw.size() > maxPrettyChars) return false;
        QJsonParseError parseError;
        const QJsonDocument parsed = QJsonDocument::fromJson(pageState->raw.toUtf8(), &parseError);
        if (parsed.isNull()) return false;
        rawEditor->setPlainText(QString::fromUtf8(parsed.toJson(QJsonDocument::Indented)));
        pageState->pretty = true;
        updatePageStatus();
        return true;
    };
    updatePageStatus();
    // Common requests are already complete in the first page. Show those in
    // readable form immediately; retain the byte-for-byte original separately.
    if (captured && !pageState->more && pageState->raw.size() <= 300000)
        showPrettyJson();
    connect(loadMore, &QPushButton::clicked, dialog,
            [this, dialog, itemId, pageState, rawEditor, updatePageStatus, showPrettyJson, loadMore]() {
        loadMore->setEnabled(false);
        const QJsonObject reply = backend_.call("modelCallDetail",
                                                 {{"itemId", itemId},
                                                  {"bodyOffset", static_cast<double>(pageState->next)},
                                                  {"bodyLimit", 200000}});
        if (!reply.value("ok").toBool()) {
            QMessageBox::warning(dialog, QStringLiteral("加载请求失败"), reply.value("error").toString());
            loadMore->setEnabled(true);
            return;
        }
        const QJsonObject page = reply.value("result").toObject();
        const qint64 offset = page.value("bodyOffset").toInteger();
        const qint64 next = page.value("bodyNextOffset").toInteger();
        if (page.isEmpty() || offset != pageState->next || next <= offset) {
            QMessageBox::warning(dialog, QStringLiteral("加载请求失败"), QStringLiteral("请求分页不连续，已停止加载。"));
            pageState->more = false;
            updatePageStatus();
            return;
        }
        const QString chunk = page.value("requestBodyText").toString();
        pageState->raw += chunk;
        const int previousScroll = rawEditor->verticalScrollBar()->value();
        QTextCursor cursor = rawEditor->textCursor();
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(chunk);
        rawEditor->verticalScrollBar()->setValue(previousScroll);
        pageState->pretty = false;
        pageState->next = next;
        pageState->total = page.value("requestBodyChars").toInteger(pageState->total);
        pageState->more = page.value("hasMore").toBool();
        updatePageStatus();
        if (!pageState->more && pageState->raw.size() <= 300000) showPrettyJson();
        loadMore->setEnabled(true);
    });
    connect(beautify, &QPushButton::clicked, dialog, [dialog, showPrettyJson]() {
        if (!showPrettyJson())
            QMessageBox::information(dialog, QStringLiteral("无法美化请求"),
                                     QStringLiteral("请先加载完整且有效的 JSON 请求；超过 200 万字的请求请复制原文到编辑器查看。"));
    });
    connect(showRaw, &QPushButton::clicked, dialog, [pageState, rawEditor, updatePageStatus]() {
        rawEditor->setPlainText(pageState->raw);
        pageState->pretty = false;
        updatePageStatus();
    });
    connect(copyRaw, &QPushButton::clicked, dialog, [pageState]() {
        QGuiApplication::clipboard()->setText(pageState->raw);
    });
    connect(copy, &QPushButton::clicked, dialog, [tabs, pageEdits]() {
        if (auto *editor = pageEdits.value(tabs->currentWidget(), nullptr))
            QGuiApplication::clipboard()->setText(editor->toPlainText());
    });
    connect(close, &QPushButton::clicked, dialog, &QDialog::close);
    dialog->show();
}
void WorkflowEditor::renderTraceItems() {
    steps_->clear();
    const QJsonObject state = agentStates_.value(selectedNodeId_);
    QString status = state.value("status").toString();
    if (status.isEmpty() && !hasSnapshot_ && selectedNodeId_ == "legacy-agent")
        for (const QJsonValue &value : turns_) if (value.toObject().value("id").toString() == modeTurnId_) {
            status = value.toObject().value("status").toString(); break;
        }
    if (status.isEmpty()) status = QStringLiteral("未执行");
    QStringList summary{QStringLiteral("状态：") + status};
    if (!state.value("model").toString().isEmpty()) summary << QStringLiteral("模型：") + state.value("model").toString();
    if (state.contains("inputTokens") || state.contains("outputTokens"))
        summary << QStringLiteral("用量：输入 %1 · 输出 %2 token")
                   .arg(state.value("inputTokens").toInteger()).arg(state.value("outputTokens").toInteger());
    if (state.contains("usageKnown") && !state.value("usageKnown").toBool())
        summary << QStringLiteral("用量由模型返回值决定，当前不完整");
    if (state.contains("durationMs")) summary << QStringLiteral("耗时：%1 ms").arg(state.value("durationMs").toInteger());
    if (!state.value("startedAt").toString().isEmpty()) summary << QStringLiteral("开始：") + state.value("startedAt").toString();
    if (!state.value("finishedAt").toString().isEmpty()) summary << QStringLiteral("结束：") + state.value("finishedAt").toString();
    traceStatusLabel_->setText(summary.join('\n'));
    for (const QString &id : agentItemOrder_.value(selectedNodeId_)) {
        const QJsonObject item = itemStates_.value(id);
        const QJsonObject data = item;
        const QString type = item.value("type").toString();
        if (type == "user") continue;
        auto *row = new QTreeWidgetItem(steps_, {itemTitle(type, data), data.value("status").toString()});
        row->setData(0, Qt::UserRole, id);
        row->setToolTip(0, itemTitle(type, data));
    }
    QString taskPrompt;
    for (const auto &value : turns_) if (value.toObject().value("id").toString() == modeTurnId_) {
        taskPrompt = value.toObject().value("prompt").toString(); break;
    }
    QString details;
    if (!taskPrompt.isEmpty()) details += QStringLiteral("本轮用户任务：\n") + taskPrompt + "\n\n";
    if (!state.value("output").toString().isEmpty())
        details += QStringLiteral("智能体输出：\n") + safeOutput(state.value("output").toString()) + "\n\n";
    if (!state.value("reason").toString().isEmpty())
        details += QStringLiteral("结束原因：\n") + state.value("reason").toString() + "\n\n";
    details += QStringLiteral("运行元数据：\n") + QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Indented));
    if (details.size() > 80000) details = details.left(80000) + QStringLiteral("\n[详情已截断]");
    detail_->setPlainText(details);
}
void WorkflowEditor::updateNode(const QString &id, const QString &key, const QJsonValue &value) {
    if (!projectId_.isEmpty() || !modeTurnId_.isEmpty() || id.isEmpty() || nodeById(id).value("type").toString() != "agent") return;
    QJsonArray nodes = definition_.value("nodes").toArray();
    for (int i = 0; i < nodes.size(); ++i) {
        QJsonObject node = nodes.at(i).toObject();
        if (node.value("id").toString() != id) continue;
        node.insert(key, value); nodes.replace(i, node); break;
    }
    definition_.insert("nodes", nodes); markDirty();
}
void WorkflowEditor::markDirty() {
    if (!projectId_.isEmpty() || !modeTurnId_.isEmpty()) return;
    dirty_ = true; updateControls();
}
void WorkflowEditor::updateControls() {
    const bool editable = projectId_.isEmpty() && modeTurnId_.isEmpty();
    const bool inner = !drilledAgentId_.isEmpty();
    const auto nodes = orderedNodes(definition_);
    int agentCount = 0, selectedIndex = -1;
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes[i].value("type").toString() == "agent") ++agentCount;
        if (nodes[i].value("id").toString() == selectedNodeId_) selectedIndex = i;
    }
    const bool agentSelected = editable && nodeById(selectedNodeId_).value("type").toString() == "agent";
    addButton_->setVisible(!inner && editable); removeButton_->setVisible(!inner && editable);
    upButton_->setVisible(!inner && editable); downButton_->setVisible(!inner && editable);
    templateButton_->setVisible(!inner && editable);
    backToWorkflowButton_->setVisible(inner);
    addButton_->setEnabled(!inner && editable && agentCount < 8);
    removeButton_->setEnabled(!inner && agentSelected && agentCount > 1);
    upButton_->setEnabled(!inner && agentSelected && selectedIndex > 1);
    downButton_->setEnabled(!inner && agentSelected && selectedIndex >= 0 && selectedIndex < nodes.size() - 2);
    saveButton_->setEnabled(editable && dirty_);
    draftButton_->setVisible(false);
}
void WorkflowEditor::saveDefinition() {
    if (!projectId_.isEmpty() || !modeTurnId_.isEmpty()) return;
    for (const auto &value : definition_.value("nodes").toArray()) {
        const QJsonObject node = value.toObject();
        if (node.value("type").toString() != "agent") continue;
        if (node.value("name").toString().trimmed().isEmpty() || node.value("prompt").toString().size() > 12000) {
            QMessageBox::warning(this, QStringLiteral("流程配置无效"), QStringLiteral("智能体名称不能为空，系统指令最多 12000 字。")); return;
        }
    }
    const QJsonObject reply = projectId_.isEmpty()
        ? backend_.call("saveGlobalWorkflow", {{"definition", definition_},
                                              {"expectedRevision", projectDefinition_.value("revision").toInt()}})
        : backend_.call("saveWorkflow", {{"projectId", projectId_}, {"definition", definition_},
                                         {"expectedRevision", projectDefinition_.value("revision").toInt()}});
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this, QStringLiteral("保存流程失败"), reply.value("error").toString()); return;
    }
    projectDefinition_ = reply.value("result").toObject();
    definition_ = projectDefinition_; dirty_ = false;
    modeLabel_->setText(QStringLiteral("已保存版本 %1；从下一轮任务开始生效。运行中的任务继续使用启动时的快照。")
                        .arg(projectDefinition_.value("revision").toInt()));
    updateControls();
}
void WorkflowEditor::addAgent() {
    if (!modeTurnId_.isEmpty()) return;
    QVector<QJsonObject> nodes = orderedNodes(definition_);
    int count = 0; for (const auto &node : nodes) if (node.value("type").toString() == "agent") ++count;
    if (count >= 8) return;
    int at = nodes.size() - 1;
    for (int i = 0; i < nodes.size(); ++i) if (nodes[i].value("id").toString() == selectedNodeId_
                                             && nodes[i].value("type").toString() != "end") { at = i + 1; break; }
    const QString id = "agent-" + QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
    QJsonObject node{{"id", id}, {"type", "agent"}, {"name", QStringLiteral("智能体 %1").arg(count + 1)},
                     {"providerId", ""}, {"prompt", QStringLiteral("围绕用户任务完成当前节点的职责，并清楚交接结果。")}, {"tools", false}, {"enabled", true}};
    nodes.insert(at, node); selectedNodeId_ = id; replaceOrderedNodes(nodes);
}
void WorkflowEditor::removeAgent() {
    if (!modeTurnId_.isEmpty()) return;
    QVector<QJsonObject> nodes = orderedNodes(definition_);
    int count = 0; for (const auto &node : nodes) if (node.value("type").toString() == "agent") ++count;
    if (count <= 1) return;
    for (int i = 0; i < nodes.size(); ++i) if (nodes[i].value("id").toString() == selectedNodeId_) {
        nodes.removeAt(i); selectedNodeId_ = nodes[qMin(i, nodes.size() - 2)].value("id").toString(); break;
    }
    replaceOrderedNodes(nodes);
}
void WorkflowEditor::moveAgent(int direction) {
    if (!modeTurnId_.isEmpty()) return;
    QVector<QJsonObject> nodes = orderedNodes(definition_);
    int index = -1;
    for (int i = 0; i < nodes.size(); ++i) if (nodes[i].value("id").toString() == selectedNodeId_) { index = i; break; }
    const int other = index + direction;
    if (index < 1 || other < 1 || other >= nodes.size() - 1) return;
    nodes.swapItemsAt(index, other); replaceOrderedNodes(nodes);
}
void WorkflowEditor::useThreeAgentTemplate() {
    if (!modeTurnId_.isEmpty() || !drilledAgentId_.isEmpty()) return;
    if (dirty_ && !confirmDiscard()) return;
    const QVector<QJsonObject> existing = orderedNodes(definition_);
    if (existing.size() < 3) return;
    const auto makeAgent = [](const QString &id, const QString &name, const QString &prompt) {
        return QJsonObject{{"id", id}, {"type", "agent"}, {"name", name},
                           {"providerId", ""}, {"prompt", prompt}, {"tools", true}};
    };
    QVector<QJsonObject> nodes{
        existing.first(),
        makeAgent("plan-agent", QStringLiteral("分析与规划"),
                  QStringLiteral("先理解用户目标、项目现状与关键约束，给出简洁实施计划。优先搜索和读取相关代码，重点是分析与交接；若需要执行写入或命令，仍依当前回合审批设置处理。")),
        makeAgent("implement-agent", QStringLiteral("编码实现"),
                  QStringLiteral("根据用户任务和前序分析完成必要修改，及时验证关键行为。使用文件和命令工具时遵守工作区边界与审批规则，并给下一智能体交接修改内容及待验证点。")),
        makeAgent("verify-agent", QStringLiteral("验证与总结"),
                  QStringLiteral("检查实现是否满足用户目标，运行合适的构建或测试，报告已验证内容、仍存在的限制和最终结果。发现问题时可继续修复，但必须如实说明。")),
        existing.last()
    };
    selectedNodeId_ = "plan-agent";
    replaceOrderedNodes(nodes);
    modeLabel_->setText(QStringLiteral("已生成 3 智能体可编辑草稿：分析与规划 → 编码实现 → 验证与总结。尚未保存；保存后才影响后续回合。每轮会依次调用三个节点，可能增加模型用量。"));
}
void WorkflowEditor::useTraceAsDraft() {
    if (modeTurnId_.isEmpty() || traceDefinition_.isEmpty() || !hasSnapshot_) return;
    QJsonObject copy = traceDefinition_;
    copy.insert("revision", projectDefinition_.value("revision").toInt());
    definition_ = copy; dirty_ = true;
    const QSignalBlocker blocker(runCombo_); runCombo_->setCurrentIndex(0);
    modeTurnId_.clear(); selectedNodeId_.clear();
    modeLabel_->setText(QStringLiteral("已从历史快照创建草稿；原回合保持只读。保存后仅影响后续回合。"));
    renderCanvas(); updateControls();
}
void WorkflowEditor::closeEvent(QCloseEvent *event) {
    if (confirmDiscard()) event->accept(); else event->ignore();
}
