#include "workflow_editor.hpp"
#include "theme.hpp"

#include <QComboBox>
#include <QFont>
#include <QGuiApplication>
#include <QClipboard>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTextCursor>
#include <QTextOption>
#include <QTimer>
#include <QTreeWidget>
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
    if (status == "skipped") return "已跳过";
    if (status == "completed") return QStringLiteral("已完成");
    if (status == "running" || status == "inProgress") return QStringLiteral("运行中");
    if (status == "failed") return QStringLiteral("失败");
    if (status == "interrupted") return QStringLiteral("已中断");
    if (status == "waiting") return QStringLiteral("等待用户");
    if (status == "accepted") return QStringLiteral("已批准");
    if (status == "declined") return QStringLiteral("已拒绝");
    if (status == "answered") return QStringLiteral("已回答");
    if (status == "queued") return QStringLiteral("已排队");
    if (status == "auto") return QStringLiteral("自动批准");
    return status;
}
QString itemTitle(const QString &type, const QJsonObject &data) {
    const QString name = data.value("name").toString();
    const QJsonObject args = data.value("arguments").toObject();
    if (type == "assistant") return QStringLiteral("模型回复");
    if (type == "user") return QStringLiteral("用户补充");
    if (name == "list_files") return QStringLiteral("列出项目文件");
    if (name == "start_background_job") return QStringLiteral("启动后台任务");
    if (name == "run_command") return QStringLiteral("运行命令 · ") + shortText(args.value("command").toString(), 55);
    if (name == "search_code") return QStringLiteral("搜索代码 · ") + shortText(args.value("query").toString(), 55);
    if (name == "read_file") return QStringLiteral("读取文件 · ") + shortText(args.value("path").toString(), 55);
    if (name == "apply_patch" || name == "write_file") return QStringLiteral("编辑文件 · ") + shortText(args.value("path").toString(), 55);
    if (name == "ask_user") return QStringLiteral("向用户提问");
    return name.isEmpty() ? QStringLiteral("工具操作") : name;
}
QPair<QString,QString> decisionText(const QString &branch) {
    if (branch == "observe" || branch == "retry") return {"工具结果返回模型","根据执行结果继续判断"};
    if (branch == "steer") return {"接收用户补充","带入新指令继续当前任务"};
    if (branch == "handoff") return {"本步已完成","将结论交给下一位智能体"};
    if (branch == "finish") return {"模型已给出答复","本次未请求工具，结束本轮"};
    return {"分支 · "+branch, {}};
}
QString resourceKind(const QString &kind) {
    static const QHash<QString, QString> labels{
        {"web_search", "联网搜索"}, {"knowledge_http", "知识库"}, {"vector_http", "向量检索"},
        {"api_http", "第三方 API"}, {"database_sqlite", "只读数据库"}, {"git", "Git"},
        {"skills", "Skills"}, {"mcp_stdio", "MCP"}, {"crawler", "网页抓取"}, {"download", "下载"}};
    return labels.value(kind, kind);
}
QString prettyObject(const QJsonObject &object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented)).trimmed();
}
bool isRunning(const QString &status) {
    return status == "inProgress" || status == "running";
}
bool isDecision(const QString &type) {
    return type == "condition" || type == "loop";
}
} // namespace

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
        setToolTip(title_ + "\n" + caption_);
    }
    std::function<void()> onAgentClick;
    QString id() const { return id_; }
    QString title() const { return title_; }
    QString kind() const { return kind_; }
    void setDark(bool dark) { dark_ = dark; update(); }
protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override {
        if (onAgentClick && event->button() == Qt::LeftButton) onAgentClick();
        QGraphicsRectItem::mousePressEvent(event);
    }
    void hoverEnterEvent(QGraphicsSceneHoverEvent *event) override {
        hovered_ = true; update(); QGraphicsRectItem::hoverEnterEvent(event);
    }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override {
        hovered_ = false; update(); QGraphicsRectItem::hoverLeaveEvent(event);
    }
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *) override {
        painter->setRenderHint(QPainter::Antialiasing);
        const QColor fill = kind_ == "model" || kind_ == "agent" ? QColor(dark_ ? "#2a3144" : "#eaf0fc")
                            : kind_ == "tool" ? QColor(dark_ ? "#293a39" : "#e5f3eb")
                            : kind_ == "loop" ? QColor(dark_ ? "#443325" : "#fff0da")
                            : kind_ == "condition" || kind_ == "decision" ? QColor(dark_ ? "#33304b" : "#f2ebfc")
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


WorkflowEditor::WorkflowEditor(BackendClient &backend, QString, QString sessionId,
                               QString preferredTurnId, QWidget *parent)
    : QDialog(parent), backend_(backend), sessionId_(std::move(sessionId)) {
    setObjectName("workflowEditor");
    setWindowTitle(QStringLiteral("工作流 · 运行记录"));
    resize(1320, 810); setMinimumSize(880, 580);
    setAttribute(Qt::WA_DeleteOnClose);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 15, 18, 16); layout->setSpacing(10);
    auto *top = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("工作流 · 运行记录"), this);
    title->setStyleSheet("font-size:18px;font-weight:700;"); top->addWidget(title);
    top->addSpacing(12);
    runCombo_ = new QComboBox(this); runCombo_->setMinimumWidth(260);
    top->addWidget(runCombo_, 1);
    top->addWidget(new QLabel(QStringLiteral("只读"), this));
    layout->addLayout(top);

    auto *navigation = new QHBoxLayout;
    backToWorkflowButton_ = new QPushButton(QStringLiteral("← 返回工作流"), this);
    backToWorkflowButton_->setObjectName("backToWorkflowButton");
    navigation->addWidget(backToWorkflowButton_);
    flowBreadcrumb_ = new QLabel(this); flowBreadcrumb_->setObjectName("workflowBreadcrumb");
    flowBreadcrumb_->setTextFormat(Qt::PlainText);
    navigation->addWidget(flowBreadcrumb_, 1);
    auto *zoomOut = new QPushButton(QStringLiteral("−"), this);
    auto *fit = new QPushButton(QStringLiteral("适应画布"), this);
    auto *zoomIn = new QPushButton(QStringLiteral("＋"), this);
    zoomOut->setFixedWidth(35); zoomIn->setFixedWidth(35);
    navigation->addWidget(zoomOut); navigation->addWidget(fit); navigation->addWidget(zoomIn);
    layout->addLayout(navigation);
    modeLabel_ = new QLabel(this); modeLabel_->setWordWrap(true); modeLabel_->setTextFormat(Qt::PlainText);
    modeLabel_->setObjectName("workflowRouteSummary");
    layout->addWidget(modeLabel_);

    auto *split = new QSplitter(Qt::Horizontal, this); split->setChildrenCollapsible(false);
    view_ = new QGraphicsView(split); view_->setObjectName("workflowCanvas");
    scene_ = new QGraphicsScene(view_); view_->setScene(scene_);
    view_->setRenderHint(QPainter::Antialiasing);
    view_->setDragMode(QGraphicsView::ScrollHandDrag);
    split->addWidget(view_);
    auto *inspector = new QWidget(split); inspector->setMinimumWidth(312);
    auto *right = new QVBoxLayout(inspector); right->setContentsMargins(12, 6, 0, 0); right->setSpacing(8);
    nodeTypeLabel_ = new QLabel(inspector); nodeTypeLabel_->setWordWrap(true);
    nodeTypeLabel_->setTextFormat(Qt::PlainText); nodeTypeLabel_->setStyleSheet("font-size:15px;font-weight:650;");
    right->addWidget(nodeTypeLabel_);
    traceStatusLabel_ = new QLabel(inspector); traceStatusLabel_->setWordWrap(true);
    traceStatusLabel_->setTextFormat(Qt::PlainText); right->addWidget(traceStatusLabel_);
    openAgentFlowButton_ = new QPushButton(QStringLiteral("查看内部流程 →"), inspector);
    openAgentFlowButton_->setObjectName("openAgentFlowButton"); right->addWidget(openAgentFlowButton_);
    steps_ = new QTreeWidget(inspector); steps_->setRootIsDecorated(false);
    steps_->setObjectName("workflowTraceSteps");
    steps_->setHeaderLabels({QStringLiteral("运行步骤"), QStringLiteral("状态")});
    steps_->header()->setStretchLastSection(false);
    steps_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    steps_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    right->addWidget(steps_, 2);
    detail_ = new QPlainTextEdit(inspector); detail_->setReadOnly(true);
    detail_->setObjectName("workflowStepDetails");
    right->addWidget(detail_, 3);
    fullModelCallButton_ = new QPushButton(QStringLiteral("展开完整调用 →"), inspector);
    fullModelCallButton_->setObjectName("fullModelCallButton");
    fullModelCallButton_->setToolTip(QStringLiteral("查看并复制完整系统提示词、实际请求、模型返回和工具调用"));
    right->addWidget(fullModelCallButton_);
    split->addWidget(inspector); split->setSizes({860, 420}); layout->addWidget(split, 1);

    pollTimer_ = new QTimer(this); pollTimer_->setInterval(1200);
    connect(pollTimer_, &QTimer::timeout, this, [this]() { if (isVisible()) fetchTrace(false); });
    connect(runCombo_, &QComboBox::currentIndexChanged, this, [this]() { selectRun(); });
    connect(backToWorkflowButton_, &QPushButton::clicked, this, [this]() {
        drilledAgentId_.clear(); selectedInnerStepId_.clear();
        renderCanvas(true);
    });
    connect(openAgentFlowButton_, &QPushButton::clicked, this, [this]() { openAgentFlow(selectedNodeId_); });
    connect(fullModelCallButton_, &QPushButton::clicked, this, [this]() { showModelCallDialog(); });
    connect(zoomIn, &QPushButton::clicked, this, [this]() { view_->scale(1.17, 1.17); });
    connect(zoomOut, &QPushButton::clicked, this, [this]() { view_->scale(1.0 / 1.17, 1.0 / 1.17); });
    connect(fit, &QPushButton::clicked, this, &WorkflowEditor::fitCanvas);
    connect(scene_, &QGraphicsScene::selectionChanged, this, [this]() {
        if (renderingCanvas_ || scene_->selectedItems().isEmpty()) return;
        auto *card = dynamic_cast<FlowStepCard *>(scene_->selectedItems().first());
        if (!card) return;
        const QString id = card->id();
        if (drilledAgentId_.isEmpty()) selectedNodeId_ = id; else selectedInnerStepId_ = id;
        {
            const QSignalBlocker blocker(steps_);
            for (int i = 0; i < steps_->topLevelItemCount(); ++i)
                if (steps_->topLevelItem(i)->data(0, Qt::UserRole).toString() == id) {
                    steps_->setCurrentItem(steps_->topLevelItem(i)); break;
                }
        }
        renderInspector();
        if (card->kind() == "agent" || isDecision(card->kind()))
            QTimer::singleShot(0, this, [this, id]() { openAgentFlow(id); });
    });
    connect(steps_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item) return;
        const QString id = item->data(0, Qt::UserRole).toString();
        if (auto *card = cards_.value(id)) {
            view_->ensureVisible(card);
            scene_->clearSelection(); card->setSelected(true);
        }
    });
    applyTheme(ThemeManager::instance().dark());
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, [this](bool dark) { applyTheme(dark); });
    loadTurns(preferredTurnId);
}


WorkflowEditor::~WorkflowEditor() {
    if (pollTimer_) pollTimer_->stop();
    if (scene_) {
        scene_->disconnect(this);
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
        QPushButton#fullModelCallButton { background:#c9d8fb; color:#1b2231; font-weight:bold; border:0; }
        QPushButton#fullModelCallButton:hover { background:#e1e9ff; color:#15213b; }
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
        QPushButton#fullModelCallButton { background:#285ba8; color:#ffffff; font-weight:bold; border:0; }
        QPushButton#fullModelCallButton:hover { background:#1c4d96; color:#ffffff; }
        QTreeWidget::item { padding:5px 2px; color:#263448; }
        QTreeWidget::item:hover { background:#e4edfa; color:#153a70; }
        QTreeWidget::item:selected:active { background:#2f61aa; color:#ffffff; }
        QTreeWidget::item:selected:!active { background:#d1e0f5; color:#163d75; }
    )"));
    flowBreadcrumb_->setStyleSheet(dark ? QStringLiteral("color:#c9d7f7;font-weight:600;")
                                        : QStringLiteral("color:#22549b;font-weight:600;"));
    modeLabel_->setStyleSheet(dark ? QStringLiteral("color:#b9bfcc;") : QStringLiteral("color:#4f5e70;"));
    traceStatusLabel_->setStyleSheet(dark ? QStringLiteral("color:#c0c7d5;")
                                           : QStringLiteral("color:#455569;"));
    scene_->setBackgroundBrush(QColor(dark ? "#1d1e24" : "#fafbfd"));
    for (FlowStepCard *card : cards_) card->setDark(dark);
    for (QGraphicsItem *item : scene_->items()) {
        if (auto *heading = dynamic_cast<QGraphicsTextItem *>(item))
            heading->setDefaultTextColor(QColor(dark ? "#98a7c8" : "#425e85"));
        if (auto *edge = dynamic_cast<QGraphicsPathItem *>(item))
            edge->setPen(QPen(QColor(dark ? "#798397" : "#8b9db4"), 2));
    }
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


void WorkflowEditor::loadTurns(const QString &preferredTurnId) {
    turns_ = call("turns", {{"sessionId", sessionId_}}).toArray();
    const QSignalBlocker blocker(runCombo_);
    runCombo_->clear();
    for (int i = turns_.size() - 1; i >= 0; --i) {
        const QJsonObject turn = turns_.at(i).toObject();
        const QString title = shortText(turn.value("prompt").toString(), 36);
        runCombo_->addItem(turn.value("startedAt").toString().left(16) + QStringLiteral(" · ")
                           + (title.isEmpty() ? QStringLiteral("任务") : title), turn.value("id").toString());
    }
    if (!preferredTurnId.isEmpty() && runCombo_->findData(preferredTurnId) >= 0)
        runCombo_->setCurrentIndex(runCombo_->findData(preferredTurnId));
    selectRun();
}

QJsonObject WorkflowEditor::currentTurn() const {
    for (const auto &value : turns_)
        if (value.toObject().value("id") == modeTurnId_) return value.toObject();
    return {};
}
QJsonObject WorkflowEditor::nodeById(const QString &id) const {
    const QString source = agentStates_.value(id).value("nodeId").toString(id);
    for (const auto &value : traceDefinition_.value("nodes").toArray())
        if (value.toObject().value("id") == source) return value.toObject();
    return {{"name", agentStates_.value(id).value("agentName").toString(QStringLiteral("旧版任务"))}};
}
QString WorkflowEditor::visitTitle(const QString &id) const {
    const auto state = agentStates_.value(id);
    const auto name = nodeById(id).value("name").toString();
    const int visit = state.value("visit").toInt(1);
    return (state.value("nodeType") == "loop" || visit > 1)
        ? QString("第 %1 次 · %2").arg(visit).arg(name) : name;
}
QString WorkflowEditor::transitionLabel(const QString &id) const {
    const auto edge = transitions_.value(id);
    if (edge.isEmpty()) return {};
    const auto target = edge.value("to").toString();
    const auto port = edge.value("port").toString();
    QString label = edge.value("label").toString();
    if (edge.value("forced").toBool()) label = "达到循环上限 · 退出";
    else if (label.isEmpty() && port == "body") label = "继续循环";
    else if (label.isEmpty() && port == "exit") label = "退出循环";
    if (target.isEmpty()) return label;
    const auto name = nodeById(target).value("name").toString(target);
    return label.isEmpty() || label == name ? "→ " + name : label + " → " + name;
}
QString WorkflowEditor::transitionDetails(const QString &id) const {
    const auto state = agentStates_.value(id);
    const auto edge = transitions_.value(id);
    const auto node = nodeById(id);
    const auto source = state.value("nodeId").toString(id);
    const auto type = state.value("nodeType").toString(node.value("type").toString());
    QStringList lines;
    if (isDecision(type)) {
        lines << (type == "loop" ? "【循环判断】" : "【分支判断】") << visitTitle(id);
        if (!node.value("prompt").toString().isEmpty())
            lines << "本轮指令  " + node.value("prompt").toString();
        if (type == "loop") {
            if (edge.contains("iteration")) lines << QString("循环计数  %1").arg(edge.value("iteration").toInt());
            if (node.contains("maxIterations")) lines << QString("循环上限  %1").arg(node.value("maxIterations").toInt());
        }
        if (edge.isEmpty())
            lines << (isRunning(state.value("status").toString()) ? "正在判断" : "本次没有记录出口");
    }
    if (!edge.isEmpty()) {
        lines << (isDecision(type) ? "已选路径  " : "下一步  ") + transitionLabel(id);
        if (edge.value("forced").toBool()) lines << "由后端执行循环上限，未调用模型判断。";
        if (!edge.value("reason").toString().isEmpty())
            lines << "依据  " + safeOutput(edge.value("reason").toString());
        lines << QString("连线  %1 [%2] → %3").arg(source,edge.value("port").toString("next"),edge.value("to").toString());
    }
    if (isDecision(type)) {
        lines << QString() << "【当时的出口】";
        for (const auto &v : traceDefinition_.value("edges").toArray()) {
            const auto link = v.toObject();
            if (link.value("from") != source) continue;
            const auto port = link.value("port").toString();
            const auto trigger = link.value("trigger").toString();
            const auto target = link.value("to").toString();
            const QString mark = port == edge.value("port").toString() && !edge.isEmpty() ? "✓ " : "  ";
            const QString scope = !link.value("enabled").toBool(true) ? "已停用 · "
                : trigger == "chat" ? "仅对话 · " : trigger == "schedule" ? "仅定时 · " : "";
            const auto label = link.value("label").toString();
            lines << mark + scope + (label.isEmpty() ? port : label) + " → " + nodeById(target).value("name").toString(target);
        }
    }
    return lines.join('\n');
}
QString WorkflowEditor::answerVisit() const {
    // A final loop/condition can select the output of an earlier agent.
    for (auto it = agentOrder_.crbegin(); it != agentOrder_.crend(); ++it) {
        const auto type = agentStates_.value(*it).value("nodeType").toString();
        if (!isDecision(type) && type != "skipped") return *it;
    }
    return {};
}
void WorkflowEditor::selectRun() {
    pollTimer_->stop();
    modeTurnId_ = runCombo_->currentData().toString();
    drilledAgentId_.clear(); selectedInnerStepId_.clear(); selectedNodeId_.clear();
    eventCursor_ = 0; traceDefinition_ = {}; route_ = {}; rules_ = {}; workflowSnapshot_ = {};
    sources_.clear(); agentStates_.clear(); agentOrder_.clear(); agentFlowOrder_.clear(); transitions_.clear();
    itemStates_.clear(); itemTexts_.clear(); gateStates_.clear(); decisions_.clear();
    currentItems_.clear(); currentGates_.clear(); modelCallDetails_.clear();
    if (modeTurnId_.isEmpty()) {
        renderCanvas(true);
        return;
    }
    fetchTrace(true);
}
void WorkflowEditor::fetchTrace(bool reset) {
    if (loadingTrace_ || modeTurnId_.isEmpty()) return;
    loadingTrace_ = true;
    const auto previousStatus = currentTurn().value("status");
    if (!reset) {
        const auto current = call("turns", {{"sessionId", sessionId_}});
        if (current.isArray()) turns_ = current.toArray();
    }
    const qint64 previous = eventCursor_;
    bool more = false;
    constexpr int pageSize = 500;
    for (int page = 0; page < 4; ++page) {
        const QJsonArray values = call("events", {{"sessionId", sessionId_}, {"turnId", modeTurnId_},
            {"afterId", static_cast<double>(eventCursor_)}, {"limit", pageSize}}).toArray();
        for (const auto &value : values) {
            const QJsonObject event = value.toObject();
            eventCursor_ = qMax(eventCursor_, event.value("id").toInteger());
            if (event.value("turnId") == modeTurnId_) consumeTraceEvent(event);
        }
        more = values.size() == pageSize;
        if (!more) break;
    }
    if (reset || previous != eventCursor_ || previousStatus != currentTurn().value("status")) renderCanvas(reset);
    loadingTrace_ = false;
    if (more) QTimer::singleShot(0, this, [this]() { fetchTrace(false); });
    else if (isRunning(currentTurn().value("status").toString())) pollTimer_->start();
    else pollTimer_->stop();
}
void WorkflowEditor::consumeTraceEvent(const QJsonObject &event) {
    const QString type = event.value("type").toString();
    const QJsonObject data = event.value("data").toObject();
    const QString eventId = QString::number(event.value("id").toInteger());
    if (type == "workflow.snapshot") { traceDefinition_ = data.value("definition").toObject(); return; }
    if (type == "workflow.route") { if (route_.isEmpty()) route_ = data; return; }
    if (type == "execution_flow.snapshot") {
        const auto definition = data.value("definition").toObject();
        rules_ = definition.value("rules").toObject();
        workflowSnapshot_ = definition.value("agentWorkflow").toObject();
        return;
    }
    if (type == "capability.snapshot") {
        for (const auto &value : data.value("config").toObject().value("sources").toArray()) {
            const QJsonObject source = value.toObject();
            sources_.insert("source_" + source.value("id").toString(), source);
        }
        return;
    }
    if (type == "turn.started" || type == "turn.completed") {
        QJsonObject &state = agentStates_["legacy-agent"];
        if (type == "turn.started") {
            state.insert("model", data.value("model"));
            state.insert("trigger", data.value("trigger"));
            state.insert("startedAt", event.value("createdAt")); state.insert("status", "running");
        } else {
            state.insert("status", data.value("status")); state.insert("reason", data.value("reason"));
            state.insert("finishedAt", event.value("createdAt"));
        }
        return;
    }
    QString agentId = data.value("agentId").toString();
    if (agentId.isEmpty()) agentId = agentOrder_.isEmpty() ? QStringLiteral("legacy-agent") : agentOrder_.last();
    if (type == "workflow.skipped") {
        const auto id = "skipped:" + eventId;
        agentOrder_.append(id);
        agentStates_.insert(id, {{"nodeType","skipped"}, {"nodeId",data.value("nodeId")},
                                 {"status","skipped"}, {"reason",data.value("reason")}});
        transitions_.insert(id,data);
        return;
    }
    if (type == "workflow.transition") {
        const auto source = data.value("from").toString();
        if (data.value("agentId").toString().isEmpty() || data.value("nodeType") == "start") return;
        transitions_.insert(agentId, data);
        // A forced exit may not involve a model request or an agent.started event.
        if (!agentStates_.contains(agentId) && data.value("forced").toBool()) {
            auto &state = agentStates_[agentId];
            state.insert("nodeId",source); state.insert("visit",data.value("visit"));
            state.insert("nodeType","loop"); state.insert("status","completed");
            if (!agentOrder_.contains(agentId)) agentOrder_.append(agentId);
        }
        return;
    }
    if (type == "agent.started" || type == "agent.completed" || type == "agent.failed") {
        if (!agentOrder_.contains(agentId)) agentOrder_.append(agentId);
        auto &state = agentStates_[agentId];
        for (auto it = data.begin(); it != data.end(); ++it) state.insert(it.key(), it.value());
        if (type == "agent.started") state.insert("status", "running");
        return;
    }
    if (type == "execution_flow.node") {
        const QString stage = data.value("nodeId").toString();
        // The first 'route' event in earlier releases was emitted after the
        // model answered. Its tool/answer flag is already on the model card.
        if (stage != "judge" || data.value("branch").toString().isEmpty()) return;
        const QString key = "decision:" + eventId;
        decisions_.insert(key, data);
        agentFlowOrder_[agentId].append(key);
        return;
    }
    const QString rawId = data.value("itemId").toString();
    if (rawId.isEmpty()) return;
    // A provider can reuse its tool call ID on later passes. Use the event
    // sequence for disambiguation, while preserving the original RPC ID.
    if (type == "item.started") {
        const QString newKey = itemStates_.contains(rawId) ? rawId + "#" + eventId : rawId;
        currentItems_.insert(rawId, newKey);
    }
    const QString itemId = currentItems_.value(rawId, rawId);
    if (type == "gate.requested" || type == "gate.resolved" || type == "gate.confirmation") {
        if (type == "gate.requested" || !currentGates_.contains(itemId)) {
            QString key = "gate:" + itemId;
            if (gateStates_.contains(key)) key += "#" + eventId;
            currentGates_.insert(itemId, key);
            agentFlowOrder_[agentId].append(key);
        }
        auto &state = gateStates_[currentGates_.value(itemId)];
        if (type == "gate.confirmation") {
            QJsonArray confirmations = state.value("confirmations").toArray();
            confirmations.append(data.value("confirmationStep")); state.insert("confirmations", confirmations);
            return;
        }
        for (auto it = data.begin(); it != data.end(); ++it) state.insert(it.key(), it.value());
        state.insert(type == "gate.requested" ? "requestedAt" : "resolvedAt", event.value("createdAt"));
        return;
    }
    if (type != "item.started" && type != "item.delta" && type != "item.completed") return;
    if (data.value("type") == "user" && !data.value("steer").toBool()) return;
    if (!agentOrder_.contains(agentId)) agentOrder_.append(agentId);
    if (!itemStates_.contains(itemId)) agentFlowOrder_[agentId].append("item:" + itemId);
    auto &item = itemStates_[itemId];
    if (!item.contains("startedAt")) item.insert("startedAt", event.value("createdAt"));
    if (type == "item.delta") {
        auto &output = itemTexts_[itemId];
        output += data.value("delta").toString();
        if (output.size() > 80000) output = output.right(80000);
        return;
    }
    for (auto it = data.begin(); it != data.end(); ++it) item.insert(it.key(), it.value());
    if (type == "item.completed") {
        item.insert("finishedAt", event.value("createdAt"));
        if (item.value("type") == "assistant" && modelCallDetails_.value(itemId).isEmpty())
            modelCallDetails_.remove(itemId);
        if (currentGates_.contains(itemId)) agentFlowOrder_[agentId].append("result:" + itemId);
    }
}

QString WorkflowEditor::toolTitle(const QJsonObject &item) const {
    const QString name = item.value("name").toString();
    if (!sources_.contains(name)) return itemTitle(item.value("type").toString(), item);
    const auto source = sources_.value(name);
    return resourceKind(source.value("kind").toString()) + " · " + source.value("name").toString(name);
}
QString WorkflowEditor::agentOutput(const QString &id) const {
    QString output = agentStates_.value(id).value("output").toString();
    if (output.isEmpty() && id == "legacy-agent") {
        const QStringList order = agentFlowOrder_.value(id);
        for (auto it = order.crbegin(); it != order.crend(); ++it) {
            if (!it->startsWith("item:")) continue;
            const auto item = itemStates_.value(it->mid(5));
            if (item.value("type") == "assistant" && item.value("toolCalls").toArray().isEmpty()) {
                output = item.value("text").toString(itemTexts_.value(it->mid(5)));
                break;
            }
        }
    }
    return safeOutput(output);
}
QVector<WorkflowEditor::Step> WorkflowEditor::overview() const {
    QVector<Step> flow;
    if (modeTurnId_.isEmpty()) return flow;
    const auto turn = currentTurn();
    const bool scheduled = route_.value("trigger") == "schedule" || agentStates_.value("legacy-agent").value("trigger") == "schedule";
    flow.push_back({"turn:start", "input", scheduled ? "定时触发" : "收到任务",
                    shortText(turn.value("prompt").toString()), "completed"});
    for (const QString &agentId : agentOrder_) {
        const auto state = agentStates_.value(agentId);
        const auto nodeType = state.value("nodeType").toString();
        if (nodeType == "skipped") {
            flow.push_back({agentId,"skipped",visitTitle(agentId),state.value("reason").toString(),"skipped"});
            continue;
        }
        if (isDecision(nodeType)) {
            const QString selected = transitionLabel(agentId);
            flow.push_back({agentId, nodeType, visitTitle(agentId),
                selected.isEmpty() ? (nodeType == "loop" ? "循环判断" : "分支判断") : selected,
                state.value("status").toString("未记录")});
            continue;
        }
        int models = 0, tools = 0;
        for (const auto &key : agentFlowOrder_.value(agentId)) {
            if (!key.startsWith("item:")) continue;
            const auto type = itemStates_.value(key.mid(5)).value("type");
            if (type == "assistant") ++models;
            else if (type == "tool" || type == "question") ++tools;
        }
        flow.push_back({agentId, "agent", visitTitle(agentId),
            QStringLiteral("模型 %1 次 · 工具 %2 次").arg(models).arg(tools),
            state.value("status").toString("未记录")});
    }
    const QString status = turn.value("status").toString();
    if (!isRunning(status) && !status.isEmpty()) {
        const QString result = status == "completed" && !agentOrder_.isEmpty()
            ? agentOutput(answerVisit()) : agentStates_.value("legacy-agent").value("reason").toString();
        flow.push_back({"turn:end", "result", status == "completed" ? "最终回答" : "任务结束", shortText(result), status});
    }
    return flow;
}
QVector<WorkflowEditor::Step> WorkflowEditor::agentSteps(const QString &agentId) const {
    QVector<Step> flow;
    const auto state = agentStates_.value(agentId);
    const auto task = currentTurn().value("prompt").toString();
    const QString handoff = state.value("handoff").toString();
    const bool choice = isDecision(state.value("nodeType").toString());
    flow.push_back({"__input", "input", choice ? "判断条件与上下文" : handoff.isEmpty() ? "接收任务" : "接收前序交接",
                    shortText(handoff.isEmpty() ? task : handoff), "已记录"});
    int modelNumber = 0;
    const QStringList order = agentFlowOrder_.value(agentId);
    for (const auto &key : order) {
        if (key.startsWith("gate:")) {
            const QJsonObject gate = gateStates_.value(key);
            flow.push_back({key, "gate", gate.value("kind") == "question" ? "向用户澄清" : "操作审批",
                shortText(gate.value("target").toString()), gate.value("status").toString("waiting")});
        } else if (key.startsWith("decision:")) {
            const auto record = decisions_.value(key);
            const auto branch = record.value("branch").toString();
            const auto [title, caption] = decisionText(branch);
            flow.push_back({key, "decision", title, caption, record.value("status").toString()});
        } else {
            const bool result = key.startsWith("result:");
            const QString id = key.mid(result ? 7 : 5);
            const QJsonObject item = itemStates_.value(id);
            const QString type = item.value("type").toString();
            const QString status = item.value("status").toString("running");
            if (result) {
                flow.push_back({key, "result", "结果 · " + toolTitle(item),
                    shortText(item.value("result").toString(item.value("text").toString())), status});
            } else if (type == "assistant") {
                const auto calls = item.value("toolCalls").toArray();
                QString label = item.value("model").toString();
                if (!calls.isEmpty()) label += QStringLiteral(" · 请求 %1 个工具").arg(calls.size());
                flow.push_back({id, "model", QStringLiteral("第 %1 次模型调用").arg(++modelNumber), label, status});
            } else if (type == "user") {
                flow.push_back({id, "input", "用户补充", shortText(item.value("text").toString()), status});
            } else {
                const auto args = item.value("arguments").toObject();
                QString caption;
                for (const QString keyName : {"query", "name", "path", "command", "url", "question", "arguments"}) {
                    caption = args.value(keyName).toString();
                    if (!caption.isEmpty()) break;
                }
                const bool gated = currentGates_.contains(id);
                if (caption.isEmpty()) caption = item.value("name").toString();
                flow.push_back({id, "tool", toolTitle(item), shortText(caption), gated ? "已提出" : status});
            }
        }
    }
    const QString status = state.value("status").toString();
    if (!status.isEmpty() && !isRunning(status)) {
        if (choice) {
            const auto transition = transitions_.value(agentId);
            const auto path = transitionLabel(agentId);
            flow.push_back({"__result", "decision", path.isEmpty() ? "未选出路径" : path,
                shortText(transition.value("reason").toString(state.value("reason").toString())), status});
            return flow;
        }
        const int nextIndex = agentOrder_.indexOf(agentId) + 1;
        const QString title = nextIndex < agentOrder_.size()
            ? "转到 " + visitTitle(agentOrder_.at(nextIndex))
            : status == "completed" && currentTurn().value("status") == "completed" ? "最终回答" : "智能体结果";
        flow.push_back({"__result", "result", title, shortText(agentOutput(agentId)), status});
    }
    return flow;
}

void WorkflowEditor::openAgentFlow(const QString &id) {
    if (!drilledAgentId_.isEmpty() || selectedNodeId_ != id || !agentOrder_.contains(id)) return;
    drilledAgentId_ = id;
    selectedInnerStepId_.clear();
    renderCanvas(true);
}
void WorkflowEditor::renderCanvas(bool resetView) {
    const bool inner = !drilledAgentId_.isEmpty();
    const QScopedValueRollback<bool> rendering(renderingCanvas_, true);
    const QSignalBlocker blockTree(steps_);
    const QPointF center = view_->mapToScene(view_->viewport()->rect().center());
    const int indexScroll = steps_->verticalScrollBar()->value();
    cards_.clear(); scene_->clear(); steps_->clear();
    const auto flow = inner ? agentSteps(drilledAgentId_) : overview();
    backToWorkflowButton_->setVisible(inner);
    const QString version = traceDefinition_.contains("revision")
        ? QStringLiteral("工作流 v%1").arg(traceDefinition_.value("revision").toInt())
        : QStringLiteral("工作流 · 旧版记录");
    flowBreadcrumb_->setText(inner ? version + " / " + visitTitle(drilledAgentId_) + " / 内部流程"
                                  : version + QStringLiteral(" / 实际运行路径"));
    if (flow.isEmpty()) {
        modeLabel_->setText(QStringLiteral("此会话暂无运行记录。发送任务后可在这里查看工作流。"));
        flowBreadcrumb_->setText(QStringLiteral("工作流"));
        openAgentFlowButton_->hide(); fullModelCallButton_->hide();
        nodeTypeLabel_->clear(); traceStatusLabel_->clear(); detail_->clear();
        return;
    }
    QString hint;
    const bool graph = traceDefinition_.value("graphVersion").toInt() == 2;
    if (inner && isDecision(agentStates_.value(drilledAgentId_).value("nodeType").toString())) {
        const auto path = transitionLabel(drilledAgentId_);
        hint = path.isEmpty() ? visitTitle(drilledAgentId_) : "所选路径  " + shortText(path,75);
    } else if (!route_.isEmpty()) {
        hint = QStringLiteral("首个分支「%1」").arg(shortText(route_.value("routeName").toString(route_.value("routeId").toString()),70));
        if (!route_.value("reason").toString().isEmpty()) hint += " · " + shortText(route_.value("reason").toString(), 100);
    } else if (graph) {
        hint = "按实际执行顺序展示，循环的每次访问分别记录";
    } else if (traceDefinition_.isEmpty()) hint = QStringLiteral("旧版记录仅显示已保存的步骤");
    else hint = QStringLiteral("此回合没有记录分支原因");
    modeLabel_->setText(hint + (inner ? QStringLiteral(" · 点击步骤查看输入和结果")
                                     : QStringLiteral(" · 点击判断或智能体节点查看内部流程")));
    QString &selected = inner ? selectedInnerStepId_ : selectedNodeId_;
    if (selected.isEmpty()) selected = flow.at(flow.size() > 1 ? 1 : 0).id;
    const bool vertical = inner || (graph && (flow.size() > 4 || !route_.isEmpty()
        || isDecision(agentStates_.value(agentOrder_.value(0)).value("nodeType").toString())));
    if (vertical) {
        for (int lane = 0; lane < 2; ++lane) {
            auto *header = scene_->addText(inner ? (lane ? "工具与审批" : "模型与决策")
                                                 : (lane ? "智能体执行" : "输入、判断与输出"));
            header->setDefaultTextColor(QColor(themeDark_ ? "#98a7c8" : "#425e85"));
            header->setPos(lane * 330, -40);
        }
    }
    FlowStepCard *previous = nullptr;
    for (int index = 0; index < flow.size(); ++index) {
        const auto &step = flow[index];
        auto *card = new FlowStepCard(step.id, step.kind, step.title, step.caption, step.status, themeDark_);
        if (step.kind == "agent" || isDecision(step.kind)) {
            card->onAgentClick = [this, id = step.id]() {
                QTimer::singleShot(0, this, [this, id]() { openAgentFlow(id); });
            };
        }
        const bool right = inner ? step.kind == "gate" || step.kind == "tool" || step.id.startsWith("result:")
                                 : step.kind == "agent";
        card->setPos(vertical ? QPointF(right ? 330 : 0, index * 125) : QPointF(index * 308, 0));
        scene_->addItem(card); cards_.insert(step.id, card);
        auto *row = new QTreeWidgetItem(steps_, {step.title, visibleStatus(step.status)});
        row->setData(0, Qt::UserRole, step.id);
        row->setToolTip(0, step.title + "\n" + step.caption);
        if (selected == step.id) { card->setSelected(true); steps_->setCurrentItem(row); }
        if (previous) {
            const QPointF start = previous->scenePos() + (vertical ? QPointF(125, 88) : QPointF(250, 44));
            const QPointF end = card->scenePos() + (vertical ? QPointF(125, 0) : QPointF(0, 44));
            const QPointF offset = vertical ? QPointF(0, 32) : QPointF(27, 0);
            QPainterPath path(start); path.cubicTo(start + offset, end - offset, end);
            path.moveTo(end + (vertical ? QPointF(-6, -9) : QPointF(-9, -6)));
            path.lineTo(end); path.lineTo(end + (vertical ? QPointF(6, -9) : QPointF(-9, 6)));
            auto *edge = scene_->addPath(path, QPen(QColor(themeDark_ ? "#798397" : "#8b9db4"), 2));
            edge->setZValue(-2);
        }
        previous = card;
    }
    scene_->setSceneRect(scene_->itemsBoundingRect().adjusted(-40, -50, 40, 50));
    if (resetView) QTimer::singleShot(0, this, [this]() { fitCanvas(); });
    else { view_->centerOn(center); steps_->verticalScrollBar()->setValue(indexScroll); }
    renderInspector();
}
void WorkflowEditor::fitCanvas() {
    const auto bounds = scene_->sceneRect();
    if (bounds.isEmpty()) return;
    view_->resetTransform();
    const qreal scale = qBound<qreal>(0.62, view_->viewport()->width() / bounds.width(), 1.0);
    view_->scale(scale, scale);
    view_->centerOn(bounds.center().x(), drilledAgentId_.isEmpty() ? bounds.center().y() : bounds.top());
    const QString selected = drilledAgentId_.isEmpty() ? selectedNodeId_ : selectedInnerStepId_;
    if (auto *card = cards_.value(selected)) view_->ensureVisible(card);
}


QString WorkflowEditor::routeDetails() const {
    QStringList summary;
    if (traceDefinition_.value("graphVersion").toInt() == 2) {
        summary << "【本轮路径】";
        for (const auto &id : agentOrder_) {
            summary << (agentStates_.value(id).value("nodeType") == "skipped" ? "跳过 · " + visitTitle(id) : visitTitle(id));
            if (!isDecision(agentStates_.value(id).value("nodeType").toString())) continue;
            const auto transition = transitions_.value(id);
            if (transition.isEmpty()) continue;
            summary << "  " + transitionLabel(id);
            const auto reason = transition.value("reason").toString();
            if (!reason.isEmpty()) summary << "  " + shortText(reason,180);
        }
        return summary.join('\n');
    }
    if (route_.isEmpty()) summary << QStringLiteral("当时未记录分支选择。");
    else {
        summary << QStringLiteral("【选择分支】") << route_.value("routeName").toString(route_.value("routeId").toString())
                << route_.value("reason").toString();
        QStringList planned;
        for (const auto &value : route_.value("agents").toArray())
            planned << value.toObject().value("name").toString(value.toObject().value("id").toString());
        if (!planned.isEmpty()) summary << QStringLiteral("计划顺序  ") + planned.join(" → ");
    }
    QStringList actual;
    for (const auto &agent : agentOrder_) actual << nodeById(agent).value("name").toString();
    if (!actual.isEmpty()) summary << QStringLiteral("已启动  ") + actual.join(" → ");
    if (!route_.isEmpty()) {
        const auto id = route_.value("routeId").toString();
        QJsonObject selected;
        if (id == "fallback") selected = workflowSnapshot_.value("fallback").toObject();
        for (const auto &value : workflowSnapshot_.value("routes").toArray())
            if (value.toObject().value("id") == id) { selected = value.toObject(); break; }
        if (!selected.value("prompt").toString().isEmpty())
            summary << QString() << QStringLiteral("【当时的分支指令】") << selected.value("prompt").toString();
    }
    if (!rules_.value("route").toString().isEmpty()) summary << QString() << QStringLiteral("【当时的分流规则】") << rules_.value("route").toString();
    return summary.join('\n');
}
QString WorkflowEditor::stepDetails(const QString &id) const {
    const QString agent = drilledAgentId_.isEmpty() ? selectedNodeId_ : drilledAgentId_;
    const auto state = agentStates_.value(agent);
    const QString task = safeOutput(currentTurn().value("prompt").toString());
    if (id == "turn:start") return QStringLiteral("【用户任务】\n") + task + "\n\n" + routeDetails();
    if (state.value("nodeType") == "skipped") return "【已跳过】\n" + transitionDetails(agent);
    const bool choice = isDecision(state.value("nodeType").toString());
    if (choice && id == "__result") {
        auto text = transitionDetails(agent);
        if (!state.value("reason").toString().isEmpty() && transitions_.value(agent).isEmpty())
            text += "\n\n【结束原因】\n" + safeOutput(state.value("reason").toString());
        return text;
    }
    if (id == "turn:end" || id == "__result") {
        const QString agentId = id == "turn:end" ? answerVisit() : agent;
        const auto result = agentOutput(agentId);
        const auto reason = id == "turn:end" ? agentStates_.value("legacy-agent").value("reason").toString()
                                              : agentStates_.value(agentId).value("reason").toString();
        const bool failed = id == "turn:end" && currentTurn().value("status") != "completed";
        QStringList summary{failed ? QStringLiteral("【最后一次智能体输出】") : QStringLiteral("【输出】"),
                            result.isEmpty() ? QStringLiteral("未记录输出文本。") : result};
        if (id == "__result" && transitions_.contains(agent)) summary << QString() << transitionDetails(agent);
        if (!reason.isEmpty()) summary << QString() << QStringLiteral("【结束原因】") << reason;
        return summary.join('\n');
    }
    if (id == "__input" || drilledAgentId_.isEmpty()) {
        QStringList summary;
        if (choice) summary << transitionDetails(agent) << QString();
        summary << QStringLiteral("【用户任务】") << task;
        if (!state.value("handoff").toString().isEmpty())
            summary << QString() << QStringLiteral("【前序智能体交接】") << safeOutput(state.value("handoff").toString());
        if (choice) return summary.join('\n');
        const bool graph = traceDefinition_.value("graphVersion").toInt() == 2;
        if (!graph) summary << QString() << routeDetails();
        else if (transitions_.contains(agent)) summary << QString() << transitionDetails(agent);
        auto effective = state.value("capabilityIds");
        if (!effective.isArray() && graph) effective = nodeById(agent).value("capabilityIds");
        if (!effective.isArray()) for (const auto &value : route_.value("agents").toArray()) {
            const auto entry = value.toObject();
            if (entry.value("id") == state.value("nodeId").toString(agent)) {
                effective = entry.value("capabilityIds");
                break;
            }
        }
        if (effective.isArray()) {
            QStringList available;
            for (const auto &tool : effective.toArray()) {
                const QString name = tool.toString();
                const auto source = sources_.value(name);
                available << (source.isEmpty() ? name : source.value("name").toString() + "  ·  " + name);
            }
            summary << QString() << QStringLiteral("【本轮可用工具】") << (available.isEmpty() ? "无" : available.join('\n'));
        }
        const QString prompt = nodeById(agent).value("prompt").toString();
        if (!prompt.isEmpty()) summary << QString() << QStringLiteral("【智能体指令】") << prompt;
        return summary.join('\n');
    }
    if (decisions_.contains(id)) {
        const auto data = decisions_.value(id);
        const QString branch = data.value("branch").toString();
        const auto [title, caption] = decisionText(branch);
        QStringList summary{QStringLiteral("【分支】"), title, caption, QStringLiteral("事件标识  ")+branch};
        if (!data.value("reason").toString().isEmpty()) summary << data.value("reason").toString();
        if (!rules_.value("judge").toString().isEmpty())
            summary << QString() << QStringLiteral("【当时的判断规则】") << rules_.value("judge").toString();
        return summary.join('\n');
    }
    if (gateStates_.contains(id)) {
        const QJsonObject gate = gateStates_.value(id);
        QStringList summary{gate.value("kind") == "question" ? "【向用户澄清】" : "【操作审批】",
            gate.value("toolName").toString(), visibleStatus(gate.value("status").toString())};
        if (!gate.value("target").toString().isEmpty()) summary << gate.value("target").toString();
        if (!gate.value("riskReason").toString().isEmpty()) summary << QString() << QStringLiteral("【原因】") << gate.value("riskReason").toString();
        if (!gate.value("scope").toString().isEmpty()) summary << QStringLiteral("授权范围  ") + gate.value("scope").toString();
        summary << QString() << QStringLiteral("【记录】") << prettyObject(gate);
        return summary.join('\n');
    }
    const QString itemId = id.startsWith("result:") ? id.mid(7) : id;
    const auto item = itemStates_.value(itemId);
    if (item.value("type") == "user") return QStringLiteral("【用户补充】\n") + safeOutput(item.value("text").toString());
    const auto name = item.value("name").toString();
    QStringList summary{toolTitle(item), name};
    const auto source = sources_.value(name);
    if (!source.isEmpty()) {
        if (source.contains("toolName")) summary << QStringLiteral("MCP 工具  ") + source.value("toolName").toString();
    } else summary << (name.startsWith("source_") ? "此回合未保存资源信息" : "内置工具");
    if (item.contains("arguments")) summary << QString() << QStringLiteral("【输入参数】") << safeOutput(prettyObject(item.value("arguments").toObject()));
    if (item.contains("result") || item.contains("error")) {
        summary << QString() << QStringLiteral("【结果】") << safeOutput(item.value("result").toString(item.value("error").toString()));
    } else if (!itemTexts_.value(itemId).isEmpty()) {
        summary << QString() << QStringLiteral("【流式输出】") << safeOutput(itemTexts_.value(itemId));
    }
    auto metadata = item;
    for (const QString key : {"result", "error", "arguments", "text"}) metadata.remove(key);
    summary << QString() << QStringLiteral("【调用记录】") << prettyObject(metadata);
    return summary.join('\n');
}
void WorkflowEditor::renderInspector() {
    const bool inner = !drilledAgentId_.isEmpty();
    const QString id = inner ? selectedInnerStepId_ : selectedNodeId_;
    const bool isAgent = agentOrder_.contains(selectedNodeId_);
    openAgentFlowButton_->setVisible(!inner && isAgent && agentStates_.value(selectedNodeId_).value("nodeType") != "skipped");
    fullModelCallButton_->hide();
    if (!cards_.contains(id)) return;
    nodeTypeLabel_->setText(cards_.value(id)->title());
    const auto state = isAgent ? agentStates_.value(selectedNodeId_) : currentTurn();
    const auto status = state.value("status").toString("未记录");
    QStringList summary{QStringLiteral("状态：%1（%2）").arg(visibleStatus(status), status)};
    const bool forced = transitions_.value(selectedNodeId_).value("forced").toBool();
    if (forced) summary << "达到循环上限，未调用模型";
    else if (!state.value("model").toString().isEmpty()) summary << QStringLiteral("模型：") + state.value("model").toString();
    if (!forced && state.contains("inputTokens") && state.value("usageKnown").toBool(true))
        summary << QStringLiteral("输入 %1 · 输出 %2 token")
                   .arg(state.value("inputTokens").toInteger()).arg(state.value("outputTokens").toInteger());
    if (state.contains("durationMs")) summary << QStringLiteral("耗时 %1 ms").arg(state.value("durationMs").toInteger());
    traceStatusLabel_->setText(summary.join("   "));
    if (inner && cards_.value(id)->kind() == "model") {
        renderModelCallInspector(id); return;
    }
    const auto text = stepDetails(id);
    if (detail_->toPlainText() != text) detail_->setPlainText(text);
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
    if (isDecision(agentStates_.value(drilledAgentId_).value("nodeType").toString()))
        lines << transitionDetails(drilledAgentId_) << QString();
    lines << QStringLiteral("【调用信息】")
          << QStringLiteral("itemId：") + itemId
          << QStringLiteral("状态：") + visibleStatus(status) + QStringLiteral("（") + status + QStringLiteral("）");
    const QString agentName = item.value("agentName").toString(nodeById(drilledAgentId_).value("name").toString());
    if (!agentName.isEmpty()) lines << QStringLiteral("工作流节点  ") + agentName;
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
