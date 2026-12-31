#include "workflow_designer.hpp"
#include "backend_client.hpp"
#include "capability_dialog.hpp"
#include "theme.hpp"
#include "workflow_canvas.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QShortcut>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QSignalBlocker>
#include <QUuid>
#include <QVBoxLayout>

namespace {
using Entries = QList<QPair<QString,QString>>;
const Entries stages{
    {"start","接收任务"}, {"route","理解与分流"}, {"inspect","调查与检索"}, {"model","理解目标与规划"},
    {"ask","向用户澄清"}, {"tool","选择能力"}, {"approval","风险审批"}, {"execute","执行与观察"},
    {"judge","判断结果"}, {"retry","调整办法"}, {"finish","交接或回答"}
};
Entries resources(const QJsonObject &catalog) {
    Entries result{{"ask_user","提问澄清"},{"list_files","列出文件"},{"read_file","读取文件"},
        {"search_code","检索代码"},{"apply_patch","局部修改"},{"write_file","写入文件"},
        {"run_command","运行命令"},{"start_background_job","启动后台任务"}};
    for (auto &entry : result)
        if (!catalog.value("builtinTools").toObject().value(entry.first).toBool(true)) entry.second += "（停用）";
    for (const auto &v : catalog.value("sources").toArray()) {
        const auto source = v.toObject();
        result.append({"source_" + source.value("id").toString(),
            source.value("name").toString() + (source.value("enabled").toBool() ? "" : "（停用）")});
    }
    return result;
}
int indexOf(const QJsonArray &items, const QString &id) {
    for (int i=0; i<items.size(); ++i)
        if (items.at(i).toObject().value("id") == id) return i;
    return -1;
}
QLabel *label(QBoxLayout *layout, const QString &text, bool heading = false) {
    auto *l = new QLabel(text);
    l->setTextFormat(Qt::PlainText); l->setWordWrap(true);
    if (heading) l->setStyleSheet("font-size:16px;font-weight:600;padding:5px 0;");
    layout->addWidget(l);
    return l;
}
QPushButton *button(QBoxLayout *layout, const QString &title, const QString &id = {}) {
    auto *b = new QPushButton(title);
    b->setObjectName(id); b->setAutoDefault(false); layout->addWidget(b);
    return b;
}
QHBoxLayout *line(QVBoxLayout *layout) {
    auto *row = new QHBoxLayout;
    layout->addLayout(row); return row;
}
QString makeId(const QString &prefix) {
    return prefix + QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
}

QString edgeKey(const QJsonObject &e) {
    return "edge:"+e.value("from").toString()+":"+e.value("port").toString("next");
}
int edgeIndex(const QJsonArray &edges,const QString &key) {
    for (int i=0;i<edges.size();++i) if (edgeKey(edges.at(i).toObject())==key) return i;
    return -1;
}
QJsonObject getNode(const QJsonObject &draft,const QString &id) {
    for (const auto &v:draft.value("nodes").toArray()) if (v.toObject().value("id")==id) return v.toObject();
    return {};
}
QJsonObject getEdge(const QJsonObject &draft,const QString &key) {
    for (const auto &v:draft.value("edges").toArray()) if (edgeKey(v.toObject())==key) return v.toObject();
    return {};
}
QString title(const QString &kind) {
    if (kind=="start") return "开始";
    if (kind=="end") return "结束";
    if (kind=="agent") return "智能体";
    if (kind=="condition") return "条件分支";
    return "循环";
}
QString decision(const QJsonObject &graph,const QString &selection) {
    const QString target=selection.startsWith("edge:") ? getEdge(graph,selection).value("from").toString() : selection;
    QString first;
    for (const auto &v:graph.value("nodes").toArray()) {
        const auto n=v.toObject();
        if (n.value("type")!="condition" && n.value("type")!="loop") continue;
        const auto id=n.value("id").toString();
        if (target==id) return id;
        if (first.isEmpty()) first=id;
    }
    return first;
}
QString firstNode(const QJsonObject &graph) {
    auto id=decision(graph,{});
    if (!id.isEmpty()) return id;
    for (const auto &v:graph.value("nodes").toArray()) {
        if (v.toObject().value("type")=="agent") return v.toObject().value("id").toString();
    }
    return {};
}
QComboBox *modelBox(const QJsonArray &providers,QString selected,bool inherit) {
    auto *box=new QComboBox;
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    if (inherit) box->addItem("继承当前会话的模型","");
    for (const auto &v:providers) {
        const auto p=v.toObject();
        const bool enabled=p.value("enabled").toBool(true);
        if (!enabled && (!inherit || p.value("id")!=selected)) continue;
        box->addItem(p.value("name").toString()+" · "+p.value("model").toString()+(enabled ? "" : "（停用）"),
                     p.value("id").toString());
    }
    if (box->findData(selected)>=0) box->setCurrentIndex(box->findData(selected));
    return box;
}
}

WorkflowDesigner::WorkflowDesigner(BackendClient &backend, QWidget *parent, const QString &agentId)
    : QDialog(parent), backend_(backend) {
    setObjectName("workflowDesigner"); setWindowTitle("工作流");
    resize(1370, 818); setMinimumSize(955, 610);
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(18,16,18,16); root->setSpacing(10);
    auto *top=line(root);
    label(top,"工作流",true);
    version_=label(top,""); version_->setWordWrap(false);
    top->addStretch();
    undoButton_=button(top,"撤销","undoWorkflowButton");
    redoButton_=button(top,"重做","redoWorkflowButton");
    undoButton_->setToolTip("撤销上一次编辑  Ctrl+Z");
    redoButton_->setToolTip("重做  Ctrl+Y");
    connect(undoButton_,&QPushButton::clicked,this,[this]{history(true);});
    connect(redoButton_,&QPushButton::clicked,this,[this]{history(false);});
    connect(button(top,"步骤指引","workflowRulesButton"),&QPushButton::clicked,this,[this]{choose("rules:");});
    auto *catalog=button(top,"能力中心","configureCapabilitiesButton");
    auto *reset=button(top,"重新加载","reloadWorkflowButton");
    save_=button(top,"保存并用于后续回合","saveWorkflowButton"); save_->setProperty("primary",true);
    legacyNotice_=label(root,"此项目仍有独立配置。首次保存后，所有项目的新回合都会改用这里的工作流。");
    legacyNotice_->hide();
    auto *presets=line(root);
    label(presets,"模板");
    for (const auto &[preset,text] : Entries{{"specialists","按任务分工"},{"team","三步协作"},{"loop","循环改进"},{"direct","单智能体"}}) {
        const QString id = preset=="specialists" ? "specialistTemplateButton" : preset=="team" ? "threeAgentTemplateButton"
                             : preset+"TemplateButton";
        connect(button(presets,text,id),&QPushButton::clicked,this,[this,preset]{useTemplate(preset);});
    }
    presets->addSpacing(10);
    trigger_=new QComboBox(this); trigger_->setObjectName("workflowTrigger");
    trigger_->addItem("对话输入","chat"); trigger_->addItem("定时触发","schedule"); presets->addWidget(trigger_);
    example_=new QLineEdit(this); example_->setObjectName("workflowSample");
    example_->setMaxLength(1000000); example_->setClearButtonEnabled(true);
    example_->setPlaceholderText("输入示例，试判选中的条件或循环");
    presets->addWidget(example_,1);
    trial_=button(presets,"模型试判","previewWorkflowButton");
    trial_->setToolTip("仅点击后向选定模型发送示例任务及分支配置，不执行工具。");
    summary_=label(root,""); summary_->setObjectName("workflowSummary");
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *split=new QSplitter(this); split->setChildrenCollapsible(false);
    auto *left=new QWidget(split); auto *graph=new QVBoxLayout(left);
    graph->setContentsMargins(0,0,8,0);
    auto *actions=line(graph);
    connect(button(actions,"＋ 智能体","addWorkflowAgentButton"),&QPushButton::clicked,this,[this]{add("agent");});
    connect(button(actions,"＋ 条件","addConditionButton"),&QPushButton::clicked,this,[this]{add("condition");});
    connect(button(actions,"＋ 循环","addLoopButton"),&QPushButton::clicked,this,[this]{add("loop");});
    removeButton_=button(actions,"删除","deleteWorkflowButton");
    connect(removeButton_,&QPushButton::clicked,this,[this]{remove();});
    actions->addStretch();
    canvas_=new WorkflowCanvas(this);
    connect(button(actions,"−"),&QPushButton::clicked,this,[this]{canvas_->zoom(0.85);});
    connect(button(actions,"＋"),&QPushButton::clicked,this,[this]{canvas_->zoom(1.18);});
    connect(button(actions,"适应"),&QPushButton::clicked,canvas_,&WorkflowCanvas::fit);
    graph->addWidget(canvas_,1);
    label(graph,"拖动节点排列，从右侧圆点拖到目标节点连线或改接。点击连线可插入节点，Delete 删除，滚轮缩放。");
    inspector_=new QScrollArea(split); inspector_->setFrameStyle(QFrame::NoFrame);
    inspector_->setWidgetResizable(true); inspector_->setMinimumWidth(315);
    inspector_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    split->addWidget(left); split->addWidget(inspector_);
    split->setSizes({935,380}); split->setStretchFactor(0,1);
    root->addWidget(split,1);
    debounce_=new QTimer(this); debounce_->setSingleShot(true); debounce_->setInterval(290);
    connect(debounce_,&QTimer::timeout,this,[this]{preview();});
    for (const auto &keys : {QKeySequence(Qt::CTRL|Qt::Key_Z),QKeySequence(Qt::CTRL|Qt::Key_Y)}) {
        auto *shortcut=new QShortcut(keys,canvas_); shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut,&QShortcut::activated,this,[this,keys]{history(keys==QKeySequence(Qt::CTRL|Qt::Key_Z));});
    }
    connect(new QShortcut(QKeySequence::Save,this),&QShortcut::activated,save_,&QPushButton::click);
    canvas_->onSelect=[this](const QString &key){ if (selection_!=key) choose(key); };
    canvas_->onDelete=[this]{remove();};
    canvas_->onConnect=[this](QString from,QString port,QString to){link(from,port,to);};
    canvas_->onHint=[this](QString message){summary_->setText(message);};
    canvas_->onMove=[this](QString id,QPointF pos){
        auto nodes=draft_.value("nodes").toArray();
        const int i=indexOf(nodes,id); if (i<0) return;
        auto node=nodes.at(i).toObject();
        node.insert("x",pos.x()); node.insert("y",pos.y());
        nodes.replace(i,node);
        auto next=draft_; next.insert("nodes",nodes);
        change(next,"move:"+id);
    };
    connect(reset,&QPushButton::clicked,this,[this]{if (discard()) reload();});
    connect(catalog,&QPushButton::clicked,this,[this]{
        CapabilityDialog dialog(backend_,this,true); dialog.exec();
        loadCatalog(); preview(); inspect();
    });
    connect(save_,&QPushButton::clicked,this,[this]{save();});
    connect(trial_,&QPushButton::clicked,this,[this]{trial();});
    connect(example_,&QLineEdit::textChanged,this,[this]{++generation_; updateActions();});
    connect(trigger_,&QComboBox::activated,this,[this]{++generation_; preview();});
    connect(&backend_,&RpcClient::eventReceived,this,[this](const QString &name,const QJsonObject &data){
        if (name=="workflowDecisionTest" && !trialId_.isEmpty() && data.value("testId")==trialId_)
            trialFinished(data);
    },Qt::QueuedConnection);
    connect(&ThemeManager::instance(),&ThemeManager::themeChanged,this,[this]{canvas_->viewport()->update();});
    reload();
    if (!agentId.isEmpty() && !getNode(draft_,agentId).isEmpty()) choose(agentId,true);
}
void WorkflowDesigner::previewInput(const QString &text,bool schedule,const QString &projectId) {
    if (!projectId.isEmpty() && saved_.value("revision").toInt()==0) {
        const auto current=backend_.call("getWorkflow",{{"projectId",projectId}});
        legacyNotice_->setVisible(current.value("ok").toBool() && current.value("result").toObject()!=saved_);
    }
    trigger_->setCurrentIndex(schedule ? 1 : 0);
    example_->setText(text);
    preview();
}
void WorkflowDesigner::loadCatalog() {
    catalog_=backend_.call("getCapabilityConfig").value("result").toObject();
    providers_=backend_.call("providers").value("result").toArray();
}
void WorkflowDesigner::reload() {
    const auto reply=backend_.call("getGlobalWorkflow");
    if (!reply.value("ok").toBool()) {summary_->setText(reply.value("error").toString()); valid_=false; updateActions(); return;}
    draft_=saved_=reply.value("result").toObject();
    if (saved_.value("revision").toInt()>0) legacyNotice_->hide();
    undo_.clear(); redo_.clear(); ++generation_; loadCatalog();
    selection_=firstNode(draft_); preview(true); inspect();
}
bool WorkflowDesigner::discard() {
    return saved_ == draft_ || QMessageBox::question(this,"工作流尚未保存","放弃本次修改？",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes;
}
void WorkflowDesigner::reject() { if (discard()) QDialog::reject(); }

void WorkflowDesigner::choose(const QString &key,bool reveal) {
    selection_=key;
    if (reveal || key=="rules:") canvas_->select(key,reveal);
    inspect(); updateActions();
}
void WorkflowDesigner::updateActions() {
    const bool dirty=saved_!=draft_;
    version_->setText(QString("版本 %1  ·  所有项目  ·  %2").arg(saved_.value("revision").toInt()).arg(dirty ? "未保存" : "已保存"));
    save_->setEnabled((dirty || !legacyNotice_->isHidden()) && (valid_ || debounce_->isActive()));
    undoButton_->setEnabled(!undo_.isEmpty()); redoButton_->setEnabled(!redo_.isEmpty());
    const QString type=getNode(draft_,selection_).value("type").toString();
    removeButton_->setEnabled(selection_.startsWith("edge:") || type=="agent" || type=="condition" || type=="loop");
    trial_->setEnabled(valid_ && trialId_.isEmpty() && !decision(draft_,selection_).isEmpty());
    trial_->setText(trialId_.isEmpty() ? "模型试判" : "试判中…");
}
void WorkflowDesigner::change(QJsonObject next,const QString &mergeKey) {
    if (next==draft_) return;
    if (mergeKey.isEmpty() || mergeKey_!=mergeKey || !debounce_->isActive()) {
        undo_.append(Edit{draft_,selection_});
        if (undo_.size()>80) undo_.removeFirst();
    }
    redo_.clear(); mergeKey_=mergeKey; draft_=next;
    ++generation_; valid_=false; debounce_->start(); updateActions();
}
void WorkflowDesigner::replace(QJsonObject next,const QString &selected,bool fit) {
    change(next); selection_=selected;
    preview(fit); canvas_->select(selection_,true); inspect();
}
void WorkflowDesigner::history(bool back) {
    auto &from=back ? undo_ : redo_;
    auto &to=back ? redo_ : undo_;
    if (from.isEmpty() || canvas_->interacting()) return;
    to.append(Edit{draft_,selection_});
    const auto edit=from.takeLast();
    draft_=edit.graph; selection_=edit.selection; ++generation_; preview(true); inspect();
}
void WorkflowDesigner::preview(bool fit) {
    if (draft_.isEmpty()) return;
    if (canvas_->interacting()) { debounce_->start(); return; }
    debounce_->stop();
    const auto result=backend_.call("previewWorkflow",{{"definition",draft_},{"trigger",trigger_->currentData().toString()}});
    plan_=result.value("result").toObject(); valid_=result.value("ok").toBool();
    if (!valid_) summary_->setText("请检查工作流  ·  "+result.value("error").toString());
    else {
        const auto nodes=draft_.value("nodes").toArray();
        const auto edges=draft_.value("edges").toArray();
        const QString mode=decision(draft_,{}).isEmpty() ? "按连线顺序执行" : "运行时由模型选择分支";
        summary_->setText(QString("结构校验通过  ·  %1 个节点  /  %2 条连线  ·  %3，当前未调用模型").arg(nodes.size()).arg(edges.size()).arg(mode));
    }
    updateActions(); updateEffective(); canvas_->draw(draft_,plan_,selection_,fit);
}
void WorkflowDesigner::trial() {
    if (!valid_ || !trialId_.isEmpty()) return;
    const auto id=decision(draft_,selection_);
    const auto n=getNode(draft_,id);
    if (id.isEmpty()) return;
    if (example_->text().trimmed().isEmpty()) { summary_->setText("请输入试判示例。"); example_->setFocus(); return; }
    QDialog dialog(this); dialog.setWindowTitle("模型试判"); dialog.resize(456,205);
    auto *layout=new QVBoxLayout(&dialog);
    label(layout,"试判节点  ·  "+n.value("name").toString(),true);
    label(layout,"将示例、分支条件、目标节点的职责和可用工具名称发给所选模型，可能产生费用。本次仅判断一个节点，不执行工具、不发送会话历史。");
    auto *models=modelBox(providers_,n.value("providerId").toString(),false);
    models->setObjectName("trialProvider"); layout->addWidget(models);
    if (!models->count()) { QMessageBox::information(this,"模型试判","请先在能力中心配置并启用模型连接。"); return; }
    auto *actions=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    actions->button(QDialogButtonBox::Ok)->setText("发送示例"); actions->button(QDialogButtonBox::Cancel)->setText("取消");
    layout->addWidget(actions);
    connect(actions,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(actions,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted) return;
    trialGeneration_=generation_; trialNode_=id;
    const auto reply=backend_.call("testWorkflowDecision",{{"definition",draft_},{"trigger",trigger_->currentData().toString()},
        {"providerId",models->currentData().toString()},{"nodeId",id},{"prompt",example_->text()}});
    trialId_=reply.value("result").toObject().value("testId").toString();
    if (trialId_.isEmpty()) { summary_->setText(reply.value("error").toString("试判未能开始")); return; }
    summary_->setText("正在请求模型试判  ·  "+n.value("name").toString()); updateActions();
    QTimer::singleShot(180000,this,[this,request=trialId_]{
        if (trialId_==request) trialFinished({{"ok",false},{"error","等待模型响应超时"}});
    });
}
void WorkflowDesigner::trialFinished(const QJsonObject &data) {
    trialId_.clear(); updateActions();
    if (generation_!=trialGeneration_) { summary_->setText("配置或示例已改变，已跳过上一次试判结果。"); return; }
    if (!data.value("ok").toBool()) {summary_->setText("试判失败  ·  "+data.value("error").toString()); return;}
    const auto key="edge:"+trialNode_+":"+data.value("port").toString();
    const auto destination=getNode(draft_,data.value("to").toString());
    choose(key,true);
    const QString usage=data.value("inputTokens").toInt()>0 ? QString("  ·  输入 %1 / 输出 %2 token")
        .arg(data.value("inputTokens").toInt()).arg(data.value("outputTokens").toInt()) : "";
    summary_->setText("模型试判  ·  "+data.value("label").toString().simplified().left(80)+"  →  "+destination.value("name").toString()
                      +"    /    "+data.value("reason").toString().simplified().left(220)+"（未执行）"+usage);
}

void WorkflowDesigner::field(const QString &key,const QJsonValue &value) {
    const bool edge=selection_.startsWith("edge:");
    const QString listName=edge ? "edges" : "nodes";
    auto objects=draft_.value(listName).toArray();
    const int i=edge ? edgeIndex(objects,selection_) : indexOf(objects,selection_);
    if (i<0) return;
    auto item=objects.at(i).toObject(); item.insert(key,value); objects.replace(i,item);
    auto next=draft_; next.insert(listName,objects);
    change(next,selection_+":"+key);
}
void WorkflowDesigner::inspect() {
    if (auto *old=inspector_->takeWidget()) { old->hide(); old->deleteLater(); }
    auto *panel=new QWidget; auto *layout=new QVBoxLayout(panel);
    layout->setContentsMargins(8,4,8,10); layout->setSpacing(8);
    if (selection_=="rules:") stageFields(layout);
    else if (selection_.startsWith("edge:")) edgeFields(layout);
    else nodeFields(layout);
    label(layout,"可用能力",true);
    effective_=label(layout,""); effective_->setObjectName("effectiveTools");
    effective_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    updateEffective(); layout->addStretch(); inspector_->setWidget(panel);
}
void WorkflowDesigner::nodeFields(QVBoxLayout *layout) {
    const auto n=getNode(draft_,selection_);
    if (n.isEmpty()) { label(layout,"请选择一个节点或连线。"); return; }
    const auto type=n.value("type").toString();
    auto *head=line(layout); label(head,title(type),true); head->addStretch();
    if (type=="agent") {
        auto *enabled=new QCheckBox("启用"); enabled->setChecked(n.value("enabled").toBool(true));
        head->addWidget(enabled);
        connect(enabled,&QCheckBox::toggled,this,[this](bool checked){field("enabled",checked);});
    }
    auto *name=new QLineEdit(n.value("name").toString()); name->setMaxLength(80);
    name->setObjectName(type=="agent" ? "agentName" : "nodeName");
    layout->addWidget(name);
    connect(name,&QLineEdit::textChanged,this,[this](const QString &v){field("name",v);});
    if (type=="start") label(layout,"接收会话输入或定时任务。新回合按保存的工作流执行，已开始的回合保留原版本。");
    else if (type=="end") label(layout,"结束本轮，返回最后一位智能体的输出。");
    else {
        auto *models=modelBox(providers_,n.value("providerId").toString(),true);
        models->setObjectName("nodeProvider"); layout->addWidget(models);
        connect(models,&QComboBox::activated,this,[this,models]{field("providerId",models->currentData().toString());});
        if (type=="agent") {
            auto *tools=new QCheckBox("允许调用工具与资料源");
            tools->setChecked(n.value("tools").toBool()); layout->addWidget(tools);
            auto *pick=button(layout,n.contains("capabilityIds") ? QString("指定 %1 项能力…").arg(n.value("capabilityIds").toArray().size())
                              : "继承全部已启用能力…","agentCapabilitiesButton");
            pick->setEnabled(tools->isChecked());
            connect(tools,&QCheckBox::toggled,this,[this,pick](bool v){field("tools",v); pick->setEnabled(v);});
            connect(pick,&QPushButton::clicked,this,[this]{editCapabilities();});
            label(layout,"系统指令");
        } else if (type=="loop") {
            auto *controls=line(layout); label(controls,"最多进入循环体"); controls->addStretch();
            auto *maximum=new QSpinBox; maximum->setRange(1,1000); maximum->setSuffix(" 次");
            maximum->setObjectName("loopIterations"); maximum->setValue(n.value("maxIterations").toInt(3));
            controls->addWidget(maximum);
            connect(maximum,&QSpinBox::valueChanged,this,[this](int value){field("maxIterations",value);});
            label(layout,"模型根据任务与最新结果判断是否继续。循环体末尾连回此节点，达到次数后自动走退出分支。");
            label(layout,"继续条件");
        } else {
            label(layout,"模型结合上下文选择一个出口。点击下方连线编辑分支条件、触发方式和目标。");
            label(layout,"判断要求");
        }
        auto *instruction=new QPlainTextEdit(n.value("prompt").toString());
        instruction->setObjectName("nodePrompt"); instruction->setFixedHeight(type=="agent" ? 142 : 95);
        instruction->setPlaceholderText(type=="agent" ? "职责、交接要求与验收标准" : "说明判断依据和信息不足时的处理方式");
        layout->addWidget(instruction);
        connect(instruction,&QPlainTextEdit::textChanged,this,[this,instruction]{field("prompt",instruction->toPlainText());});
    }
    if (type=="end") return;
    auto *exits=line(layout);
    label(exits,type=="condition" ? "分支条件" : "输出连线",true); exits->addStretch();
    if (type=="condition") {
        connect(button(exits,"＋ 分支","addBranchButton"),&QPushButton::clicked,this,[this]{
            auto edges=draft_.value("edges").toArray();
            const QJsonObject e{{"from",selection_},{"port",makeId("branch-")},{"to",""},{"label",""}};
            edges.append(e);
            auto next=draft_; next.insert("edges",edges);
            replace(next,edgeKey(e));
        });
    }
    for (const auto &v:draft_.value("edges").toArray()) {
        const auto edge=v.toObject();
        if (edge.value("from")!=selection_) continue;
        const auto target=getNode(draft_,edge.value("to").toString()).value("name").toString("未连接");
        const auto port=edge.value("port").toString("next");
        const QString note=type=="condition" ? edge.value("label").toString().simplified()
            : port=="body" ? "继续" : port=="exit" ? "退出" : "下一步";
        const QString caption=(edge.value("enabled").toBool(true) ? "" : "停用 · ")
            +(note.isEmpty() ? QString("未填写条件") : note)+"  →  "+target;
        auto *b=button(layout,caption,"inspectBranch");
        b->setProperty("edgeKey",edgeKey(edge));
        b->setText(b->fontMetrics().elidedText(caption,Qt::ElideRight,276).replace("&","&&"));
        b->setToolTip(caption.toHtmlEscaped()); b->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        connect(b,&QPushButton::clicked,this,[this,key=edgeKey(edge)]{choose(key,true);});
    }
}
void WorkflowDesigner::edgeFields(QVBoxLayout *layout) {
    const auto edge=getEdge(draft_,selection_);
    if (edge.isEmpty()) return;
    const auto from=edge.value("from").toString();
    const auto source=getNode(draft_,from);
    const auto type=source.value("type").toString();
    const auto port=edge.value("port").toString("next");
    auto *head=line(layout);
    label(head,type=="condition" ? "分支条件" : type=="loop" ? (port=="body" ? "继续循环" : "退出循环") : "连线",true);
    head->addStretch();
    auto *back=button(head,"返回起点","editSourceNode");
    connect(back,&QPushButton::clicked,this,[this,from]{choose(from,true);});
    label(layout,"来自  ·  "+source.value("name").toString());
    if (type=="condition") {
        auto *row=line(layout);
        auto *enabled=new QCheckBox("启用"); enabled->setChecked(edge.value("enabled").toBool(true));
        row->addWidget(enabled);
        connect(enabled,&QCheckBox::toggled,this,[this](bool checked){field("enabled",checked);});
        auto *mode=new QComboBox; mode->setObjectName("edgeTrigger");
        mode->addItem("对话及定时","any"); mode->addItem("仅对话","chat"); mode->addItem("仅定时","schedule");
        mode->setCurrentIndex(mode->findData(edge.value("trigger").toString("any"))); row->addWidget(mode,1);
        connect(mode,&QComboBox::activated,this,[this,mode]{field("trigger",mode->currentData().toString());});
        label(layout,"模型在什么情况下选择此分支？");
        auto *description=new QPlainTextEdit(edge.value("label").toString());
        description->setObjectName("edgeLabel"); description->setFixedHeight(116);
        description->setPlaceholderText("用自然语言说明判断标准，最多 1500 字");
        layout->addWidget(description);
        connect(description,&QPlainTextEdit::textChanged,this,[this,description]{field("label",description->toPlainText());});
    }
    label(layout,"目标节点");
    auto *targets=new QComboBox; targets->setObjectName("edgeTarget");
    targets->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    targets->addItem("未连接","");
    for (const auto &v:draft_.value("nodes").toArray()) {
        const auto n=v.toObject();
        if (n.value("type")=="start" || n.value("id")==from) continue;
        targets->addItem(n.value("name").toString()+" · "+title(n.value("type").toString()),n.value("id").toString());
    }
    targets->setCurrentIndex(targets->findData(edge.value("to").toString())); layout->addWidget(targets);
    connect(targets,&QComboBox::activated,this,[this,targets,from,port]{
        link(from,port,targets->currentData().toString());
    });
    label(layout,"从同一输出端口重新拖线即可改接。选择上方添加按钮，可在此处插入节点。");
    connect(button(layout,type=="condition" ? "删除此分支" : "断开连线","deleteEdgeButton"),&QPushButton::clicked,this,[this]{remove();});
}
void WorkflowDesigner::stageFields(QVBoxLayout *layout) {
    label(layout,"共享步骤指引",true);
    label(layout,"指引会加入模型提示词，所有分支共用。连线、循环次数和审批由后端执行。");
    auto *stage=new QComboBox; stage->setObjectName("workflowStage");
    for (const auto &[id,name] : stages) stage->addItem(name,id);
    stage->setCurrentIndex(stage->findData(stage_)); layout->addWidget(stage);
    auto *rule=new QPlainTextEdit(draft_.value("rules").toObject().value(stage_).toString());
    rule->setObjectName("workflowRule"); rule->setFixedHeight(195);
    rule->setPlaceholderText("填写共享指引，最多 1500 字。留空使用基础提示词。");
    layout->addWidget(rule);
    connect(stage,&QComboBox::currentIndexChanged,this,[this,rule,stage]{
        stage_=stage->currentData().toString();
        const QSignalBlocker blocked(rule);
        rule->setPlainText(draft_.value("rules").toObject().value(stage_).toString());
    });
    connect(rule,&QPlainTextEdit::textChanged,this,[this,rule]{
        auto rules=draft_.value("rules").toObject();
        if (rule->toPlainText().trimmed().isEmpty()) rules.remove(stage_); else rules.insert(stage_,rule->toPlainText());
        auto next=draft_; next.insert("rules",rules); change(next,"rule:"+stage_);
    });
}
void WorkflowDesigner::updateEffective() {
    if (!effective_) return;
    if (!valid_) { effective_->setText("连接完成并通过校验后显示。"); return; }
    QStringList lines;
    const auto options=resources(catalog_);
    const auto focus=selection_.startsWith("edge:") ? getEdge(draft_,selection_).value("to").toString() : selection_;
    const bool agent=getNode(draft_,focus).value("type")=="agent";
    for (const auto &v:plan_.value("agents").toArray()) {
        const auto a=v.toObject();
        if (agent && a.value("id")!=focus) continue;
        QStringList names;
        for (const auto &[key,name]:options) if (a.value("capabilityIds").toArray().contains(key)) names<<name;
        const QString count=names.isEmpty() ? QString("仅调用模型") : QString("%1 项").arg(names.size());
        lines << a.value("name").toString()+"  ·  "+(agent && !names.isEmpty() ? names.join("、") : count);
    }
    effective_->setText(lines.isEmpty() ? "已停用" : lines.join("\n"));
}
void WorkflowDesigner::editCapabilities() {
    const QString key="capabilityIds";
    const auto node=getNode(draft_,selection_);
    const auto selectedIds=node.value(key).toArray();
    QDialog dialog(this); dialog.setWindowTitle("选择能力");
    dialog.resize(485,535);
    auto *layout=new QVBoxLayout(&dialog);
    label(layout,"只可使用已启用且授权给本节点的能力。清空选择后仅调用模型。");
    auto *inherit=new QCheckBox("继承全部已启用能力，包括以后新增的能力");
    inherit->setObjectName("inheritSelection");
    inherit->setChecked(!node.contains(key)); layout->addWidget(inherit);
    auto *list = new QListWidget; layout->addWidget(list,1);
    list->setObjectName("workflowChoices");
    const auto append=[&](QString id, QString name) {
        auto *item=new QListWidgetItem(name,list); item->setData(Qt::UserRole,id);
        item->setCheckState(inherit->isChecked() || selectedIds.contains(id) ? Qt::Checked : Qt::Unchecked);
    };
    {
        const QHash<QString,QString> titles{{"mcp_stdio","MCP"},{"web_search","搜索"},{"skills","Skills"},
            {"knowledge_http","知识库"},{"vector_http","向量库"},{"api_http","第三方 API"},{"database_sqlite","数据库"},
            {"crawler","网页抓取"},{"download","下载"},{"git","Git"}};
        QHash<QString,QString> kinds;
        for (const auto &v : catalog_.value("sources").toArray()) {
            const auto source=v.toObject();
            kinds.insert("source_"+source.value("id").toString(),titles.value(source.value("kind").toString()));
        }
        for (const auto &[id,name] : resources(catalog_))
            append(id,kinds.value(id,"内置")+"  /  "+name+"    "+id);
    }
    list->setDisabled(inherit->isChecked());
    connect(inherit,&QCheckBox::toggled,list,&QWidget::setDisabled);
    auto *actions = line(layout);
    auto *clear=button(actions,"清空选择");
    connect(clear,&QPushButton::clicked,&dialog,[=]{
        inherit->setChecked(false);
        for (int i=0;i<list->count();++i) list->item(i)->setCheckState(Qt::Unchecked);
    });
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel); actions->addWidget(buttons,1);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    if (dialog.exec()!=QDialog::Accepted) return;
    QJsonArray picks;
    for (int i=0;i<list->count();++i)
        if (list->item(i)->checkState()==Qt::Checked) picks.append(list->item(i)->data(Qt::UserRole).toString());
    field(key,inherit->isChecked() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(picks));
    preview(); inspect();
}

void WorkflowDesigner::link(const QString &from,const QString &port,const QString &to) {
    const QString selection="edge:"+from+":"+port;
    auto edges=draft_.value("edges").toArray();
    const int i=edgeIndex(edges,selection);
    if (i<0) edges.append(QJsonObject{{"from",from},{"to",to},{"port",port},{"label",""}});
    else {
        auto e=edges.at(i).toObject(); e.insert("to",to); edges.replace(i,e);
    }
    auto next=draft_; next.insert("edges",edges);
    replace(next,selection);
}
void WorkflowDesigner::remove() {
    if (canvas_->interacting()) return;
    auto nodes=draft_.value("nodes").toArray();
    auto edges=draft_.value("edges").toArray();
    if (selection_.startsWith("edge:")) {
        const int index=edgeIndex(edges,selection_);
        if (index<0) return;
        edges.removeAt(index);
    } else {
        const int index=indexOf(nodes,selection_);
        if (index<0) return;
        const auto type=nodes.at(index).toObject().value("type").toString();
        if (type=="start" || type=="end") return;
        nodes.removeAt(index);
        QString successor;
        for (const auto &v:edges) {
            const auto e=v.toObject();
            if (e.value("from")==selection_ && (type=="agent" || e.value("port")=="exit"))
                successor=e.value("to").toString();
        }
        for (int j=int(edges.size())-1;j>=0;--j) {
            auto edge=edges.at(j).toObject();
            if (edge.value("from")==selection_) edges.removeAt(j);
            else if (edge.value("to")==selection_) {
                // Keep branch labels and ports available for reconnection.
                edge.insert("to",edge.value("from")==successor ? QString() : successor);
                edges.replace(j,edge);
            }
        }
    }
    auto next=draft_; next.insert("nodes",nodes); next.insert("edges",edges);
    // Do not focus another removable node under a second click.
    replace(next,{});
    if (!valid_) summary_->setText(summary_->text()+"。请改接或移除孤立节点，也可撤销删除。");
}
void WorkflowDesigner::add(const QString &kind) {
    auto nodes=draft_.value("nodes").toArray();
    auto edges=draft_.value("edges").toArray();
    if (nodes.isEmpty()) return;
    const QString id=makeId(kind+"-");
    int i=edgeIndex(edges,selection_);
    QString source=selection_;
    auto sourceNode=getNode(draft_,source);
    if (sourceNode.isEmpty() && i<0) source=firstNode(draft_);
    if (i<0) {
        for (int k=0;k<edges.size();++k) {
            const auto e=edges.at(k).toObject();
            if (e.value("from")==source || (e.value("to")==source && sourceNode.value("type")=="end")) {i=k; break;}
        }
    }
    QString target;
    auto connectNodes=[&](QString from,QString to,QString port,QString description={}){
        edges.append(QJsonObject{{"from",from},{"to",to},{"port",port},{"label",description}});
    };
    if (i>=0) {
        auto inserted=edges.at(i).toObject();
        source=inserted.value("from").toString(); target=inserted.value("to").toString();
        inserted.insert("to",id); edges.replace(i,inserted);
    } else if (sourceNode.value("type")!="end") {
        if (sourceNode.value("type")=="condition") connectNodes(source,id,makeId("branch-"),"填写此分支条件");
        else connectNodes(source,id,sourceNode.value("type")=="loop" ? "body" : "next");
    }
    sourceNode=getNode(draft_,source);
    const auto x=sourceNode.value("x").toInt();
    const auto y=sourceNode.value("y").toInt();
    // Make room in the insertion column. The relative order of existing
    // cards and all their other connections are preserved.
    for (int k=0;k<nodes.size();++k) {
        auto n=nodes.at(k).toObject();
        const auto left=n.value("x").toDouble();
        if (left>x+60) {
            n.insert("x",qMin(20000.0,left+310.0)); nodes.replace(k,n);
        }
    }
    int insertion=indexOf(nodes,source)+1;
    auto addCard=[&](QString nodeId,QString type,QString name,int position,QString prompt){
        QJsonObject node{{"id",nodeId},{"type",type},{"name",name},{"prompt",prompt},{"providerId",""},
                         {"x",qMin(20000,x+310)},{"y",qMin(20000,position)}};
        if (type=="agent") {node.insert("enabled",true);node.insert("tools",false);}
        if (type=="loop") node.insert("maxIterations",3);
        nodes.insert(insertion++,node);
    };
    if (kind=="condition") {
        addCard(id,kind,"选择处理方式",y,"根据任务目标和已有结果选择最适合的分支。");
        connectNodes(id,target,"first","按原计划继续");
        connectNodes(id,"","other","需要采用其他处理方式");
    } else if (kind=="loop") {
        const auto body=makeId("agent-");
        addCard(id,kind,"检查完成情况",y,"若结果仍不满足目标且有可行改进方法则继续，否则退出。");
        addCard(body,"agent","改进结果",y+226,"参考已有内容，补足缺失部分，交付改进后的完整结果。");
        connectNodes(id,body,"body","继续"); connectNodes(body,id,"next"); connectNodes(id,target,"exit","退出");
    } else {
        int number=1;
        for (const auto &n:nodes) if (n.toObject().value("type")=="agent") ++number;
        addCard(id,"agent",QString("智能体 %1").arg(number),y,"");
        if (!target.isEmpty()) connectNodes(id,target,"next");
    }
    auto next=draft_; next.insert("nodes",nodes); next.insert("edges",edges);
    replace(next,id,true);
}
void WorkflowDesigner::useTemplate(const QString &preset) {
    if (QMessageBox::question(this,"使用模板",
        "替换草稿中的节点与连线，保留共享步骤指引。请核对模型和工具权限，保存后才会用于所有项目的新回合。",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
    const auto reply=backend_.call("getDefaultWorkflow",{{"preset",preset}});
    if (!reply.value("ok").toBool()) {summary_->setText(reply.value("error").toString());return;}
    auto next=reply.value("result").toObject();
    for (const auto &key:{QString("rules"),QString("ruleRevision"),QString("revision")}) next.insert(key,draft_.value(key));
    loadCatalog(); replace(next,firstNode(next),true);
}
void WorkflowDesigner::save() {
    if ((draft_==saved_ && legacyNotice_->isHidden()) || canvas_->interacting()) return;
    if (debounce_->isActive()) preview();
    if (!valid_) return;
    const auto reply=backend_.call("saveGlobalWorkflow",{{"definition",draft_},{"expectedRevision",saved_.value("revision")}});
    if (!reply.value("ok").toBool()) { QMessageBox::warning(this,"保存失败",reply.value("error").toString()); return; }
    saved_=draft_=reply.value("result").toObject();
    ++generation_; undo_.clear(); redo_.clear(); legacyNotice_->hide();
    preview(); inspect();
    summary_->setText("已保存。所有项目的新回合将使用此工作流，运行中及历史回合保留原版本。");
}
