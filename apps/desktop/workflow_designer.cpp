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
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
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
QJsonArray ordered(const QJsonObject &workflow) {
    QHash<QString,QJsonObject> byId;
    QHash<QString,QString> next;
    QString id;
    for (const auto &v : workflow.value("nodes").toArray()) {
        const auto node = v.toObject();
        byId.insert(node.value("id").toString(), node);
        if (node.value("type") == "start") id = node.value("id").toString();
    }
    for (const auto &v : workflow.value("edges").toArray())
        next.insert(v.toObject().value("from").toString(),v.toObject().value("to").toString());
    QJsonArray result;
    while (byId.contains(id)) { result.append(byId.take(id)); id = next.value(id); }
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
}

WorkflowDesigner::WorkflowDesigner(BackendClient &backend, QWidget *parent, const QString &agentId)
    : QDialog(parent), backend_(backend) {
    setObjectName("workflowDesigner"); setWindowTitle("工作流");
    resize(1320, 815); setMinimumSize(910, 610);
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(18,16,18,16); root->setSpacing(10);
    auto *top = line(root);
    label(top, "工作流", true);
    version_ = label(top, ""); version_->setWordWrap(false); top->addStretch();
    examples_ = button(top, "添加预设分支", "importWorkflowRoutes");
    examples_->setToolTip("添加编程、电脑操作、知识检索三个分支，保留现有智能体和兜底分支的权限");
    connect(examples_,&QPushButton::clicked,this,[this]{
        const auto reply = backend_.call("getDefaultWorkflow");
        auto routes = reply.value("result").toObject().value("routes").toArray();
        if (routes.isEmpty()) {summary_->setText(reply.value("error").toString()); return;}
        const auto fallback=draft_.value("fallback").toObject();
        for (int i=0; i<routes.size(); ++i) {
            auto r=routes.at(i).toObject();
            for (const auto &key : {QString("agentIds"),QString("capabilityIds")})
                if (fallback.contains(key)) r.insert(key,fallback.value(key));
            routes.replace(i,r);
        }
        draft_.insert("routes",routes);
        choose("route:"+routes.first().toObject().value("id").toString());
    });
    auto *catalog = button(top,"能力中心","configureCapabilitiesButton");
    auto *reset = button(top,"重新加载");
    save_ = button(top,"保存并用于后续回合","saveWorkflowButton"); save_->setProperty("primary",true);
    legacyNotice_=label(root,"此项目仍在使用旧版独立配置。下方预览的是所有项目共用的工作流，首次保存后将取代旧版配置。");
    legacyNotice_->hide();
    auto *test = line(root);
    trigger_ = new QComboBox(this); trigger_->setObjectName("workflowTrigger");
    trigger_->addItem("对话输入","chat"); trigger_->addItem("定时触发","schedule");
    test->addWidget(trigger_);
    example_ = new QLineEdit(this); example_->setObjectName("workflowSample");
    example_->setMaxLength(1000000);
    example_->setPlaceholderText("输入示例任务，检查会匹配哪个分支、哪些智能体可以使用哪些能力");
    test->addWidget(example_, 1);
    auto *preview = button(test,"预览路径","previewWorkflowButton");
    preview->setToolTip("仅在本机匹配条件和权限，不调用模型或工具");
    summary_ = label(root,""); summary_->setObjectName("workflowSummary");
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *split = new QSplitter(this); split->setChildrenCollapsible(false);
    auto *left = new QWidget(split); auto *graph = new QVBoxLayout(left);
    graph->setContentsMargins(0,0,8,0);
    auto *actions = line(graph);
    connect(button(actions,"＋ 分支","addWorkflowRouteButton"),&QPushButton::clicked,this,[this]{add(true);});
    connect(button(actions,"＋ 智能体","addWorkflowAgentButton"),&QPushButton::clicked,this,[this]{add(false);});
    agents_ = new QComboBox(this); agents_->setMinimumWidth(100); agents_->setMaximumWidth(205);
    agents_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    agents_->setToolTip("编辑任意智能体，包括已停用或未分配的智能体");
    actions->addWidget(agents_,1);
    auto *roles = button(actions,"按任务分工","specialistTemplateButton");
    roles->setToolTip("模板 · 编程、电脑操作、知识检索、其他任务各由一位智能体负责");
    connect(roles,&QPushButton::clicked,this,[this]{
        if (QMessageBox::question(this,"按任务分工",
            "将草稿中的分支和智能体替换为四组预设，每次只运行一位智能体，模型继承会话选择。\n\n"
            "编程助手使用项目、命令和检索工具。操作助手可调用本机工具和已启用的自动化服务。"
            "资料助手只使用提问与检索类能力。其他请求交给通用助手。\n\n"
            "保留共享的步骤指引。请检查各智能体的能力，保存后生效。",
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        const auto reply=backend_.call("getDefaultWorkflow",{{"preset","specialists"}});
        if (!reply.value("ok").toBool()) {summary_->setText(reply.value("error").toString());return;}
        const auto preset=reply.value("result").toObject();
        for (const auto &key : {QString("nodes"),QString("edges"),QString("routes"),QString("fallback")})
            draft_.insert(key,preset.value(key));
        loadCatalog();
        choose("route:programming");
        if (!example_->text().trimmed().isEmpty()) {resolve(true);inspect();}
    });
    auto *team=button(actions,"三步协作","threeAgentTemplateButton");
    team->setToolTip("模板 · 规划、实施和验证三位智能体依次工作");
    connect(team,&QPushButton::clicked,this,[this]{useTemplate();});
    actions->addStretch();
    canvas_ = new WorkflowCanvas(this);
    connect(button(actions,"−"),&QPushButton::clicked,this,[this]{canvas_->zoom(0.85);});
    connect(button(actions,"＋"),&QPushButton::clicked,this,[this]{canvas_->zoom(1.18);});
    connect(button(actions,"适应"),&QPushButton::clicked,canvas_,&WorkflowCanvas::fit);
    graph->addWidget(canvas_,1);
    label(graph,"实线显示可走的路径，虚线表示展开所选智能体或返回模型。点击节点编辑。");
    inspector_ = new QScrollArea(split);
    inspector_->setFrameStyle(QFrame::NoFrame); inspector_->setWidgetResizable(true);
    inspector_->setMinimumWidth(310); inspector_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    split->addWidget(left); split->addWidget(inspector_);
    split->setSizes({900,365}); split->setStretchFactor(0,1);
    root->addWidget(split,1);

    debounce_ = new QTimer(this); debounce_->setSingleShot(true); debounce_->setInterval(250);
    connect(debounce_,&QTimer::timeout,this,[this]{resolve();});
    canvas_->onSelect = [this](const QString &id){choose(id);};
    connect(agents_,&QComboBox::activated,this,[this](int i){
        if (i>0) choose("agent:"+agents_->itemData(i).toString());
    });
    connect(reset,&QPushButton::clicked,this,[this]{if (discard()) reload();});
    connect(catalog,&QPushButton::clicked,this,[this]{
        CapabilityDialog dialog(backend_,this,true); dialog.exec();
        loadCatalog(); choose(selection_);
    });
    connect(save_,&QPushButton::clicked,this,[this]{save();});
    connect(preview,&QPushButton::clicked,this,[this]{resolve(true); inspect();});
    connect(example_,&QLineEdit::returnPressed,preview,&QPushButton::click);
    auto invalidate = [this]{debounce_->start();};
    connect(example_,&QLineEdit::textEdited,this,invalidate);
    connect(trigger_,&QComboBox::activated,this,invalidate);
    connect(&ThemeManager::instance(),&ThemeManager::themeChanged,this,[this]{resolve();});
    reload();
    if (!agentId.isEmpty() && indexOf(draft_.value("nodes").toArray(),agentId)>=0)
        choose("agent:"+agentId);
}
void WorkflowDesigner::previewInput(const QString &text, bool schedule, const QString &projectId) {
    if (!projectId.isEmpty() && saved_.value("revision").toInt()==0) {
        const auto current=backend_.call("getWorkflow",{{"projectId",projectId}});
        legacyNotice_->setVisible(current.value("ok").toBool() && current.value("result").toObject()!=saved_);
    }
    trigger_->setCurrentIndex(schedule ? 1 : 0); example_->setText(text);
    if (!text.trimmed().isEmpty()) { resolve(true); inspect(); }
}
void WorkflowDesigner::loadCatalog() {
    catalog_ = backend_.call("getCapabilityConfig").value("result").toObject();
    providers_ = backend_.call("providers").value("result").toArray();
}
void WorkflowDesigner::reload() {
    const auto response = backend_.call("getGlobalWorkflow");
    if (!response.value("ok").toBool()) {
        summary_->setText(response.value("error").toString()); save_->setEnabled(false); return;
    }
    draft_ = saved_ = response.value("result").toObject();
    loadCatalog();
    const auto routes = draft_.value("routes").toArray();
    agentId_.clear();
    choose("route:" + (routes.isEmpty() ? QString("fallback") : routes.first().toObject().value("id").toString()));
}
bool WorkflowDesigner::discard() {
    return saved_ == draft_ || QMessageBox::question(this,"工作流尚未保存","放弃本次修改？",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes;
}
void WorkflowDesigner::reject() { if (discard()) QDialog::reject(); }

void WorkflowDesigner::choose(const QString &id) {
    selection_=id;
    if (id.startsWith("route:")) {
        routeId_=id.mid(6); agentId_.clear();
    } else if (id.startsWith("agent:")) agentId_=id.mid(6);
    resolve(); inspect();
}
void WorkflowDesigner::resolve(bool match) {
    debounce_->stop();
    if (draft_.isEmpty()) return;
    QJsonObject params{{"definition",draft_},{"trigger",trigger_->currentData().toString()}};
    if (match && !example_->text().trimmed().isEmpty()) params.insert("prompt",example_->text());
    else { match=false; params.insert("inspectRouteId",routeId_); }
    const auto response = backend_.call("previewWorkflow",params);
    plan_ = response.value("result").toObject();
    const bool valid = response.value("ok").toBool();
    if (!valid) {
        summary_->setText("请检查工作流  ·  "+response.value("error").toString());
        plan_.insert("routeId", routeId_);
    } else if (match) {
        routeId_=plan_.value("routeId").toString(); selection_="route:"+routeId_;
        agentId_.clear();
    }
    const auto agents = plan_.value("agents").toArray();
    if (indexOf(agents,agentId_)<0 && !selection_.startsWith("agent:"))
        agentId_=agents.isEmpty() ? QString() : agents.first().toObject().value("id").toString();
    QStringList names;
    for (const auto &v : agents) names << v.toObject().value("name").toString();
    if (valid) summary_->setText((match ? "预览命中  ·  " : "查看分支  ·  ")+plan_.value("routeName").toString()
        + "    /    "+names.join("  →  ") + (match ? "    /    "+plan_.value("reason").toString()+"（未执行）" : ""));
    agents_->clear(); agents_->addItem("全部智能体");
    for (const auto &v : ordered(draft_)) {
        const auto node = v.toObject();
        if (node.value("type") != "agent") continue;
        agents_->addItem(node.value("name").toString() + (node.value("enabled").toBool(true) ? "" : "（停用）"),node.value("id").toString());
    }
    if (selection_.startsWith("agent:")) agents_->setCurrentIndex(agents_->findData(agentId_));
    const bool dirty = saved_ != draft_;
    examples_->setVisible(draft_.value("routes").toArray().isEmpty());
    version_->setText(QString("版本 %1  ·  所有项目  ·  %2").arg(saved_.value("revision").toInt())
         .arg(dirty ? "未保存" : "新回合生效"));
    save_->setEnabled(dirty && valid);
    updateEffective();
    canvas_->draw(draft_,plan_,agentId_,selection_,match);
}
void WorkflowDesigner::updateEffective() {
    const auto agents = plan_.value("agents").toArray();
    const bool valid = !agents.isEmpty();
    if (effective_) {
        QStringList lines;
        const auto options = resources(catalog_);
        for (const auto &v : agents) {
            const auto agent = v.toObject();
            if (selection_.startsWith("agent:") && agent.value("id") != agentId_) continue;
            QStringList used;
            for (const auto &[key,name] : options)
                if (agent.value("capabilityIds").toArray().contains(key)) used << name;
            lines << agent.value("name").toString()+"  ·  "+(used.isEmpty() ? "仅模型" : used.join("、"));
        }
        effective_->setText(!valid ? "修正配置后可查看可用能力" : lines.isEmpty() ? "当前分支不会调用此智能体" : lines.join("\n\n"));
    }
}

QJsonObject WorkflowDesigner::selected() const {
    const bool agent = selection_.startsWith("agent:");
    if (!agent && routeId_ == "fallback" && !draft_.contains("fallback"))
        return {{"name","其他请求"},{"prompt",""}};
    if (!agent && routeId_ == "fallback") return draft_.value("fallback").toObject();
    const auto items = draft_.value(agent ? "nodes" : "routes").toArray();
    const int index = indexOf(items, agent ? agentId_ : routeId_);
    return index>=0 ? items.at(index).toObject() : QJsonObject{};
}
void WorkflowDesigner::setField(const QString &key, const QJsonValue &value) {
    auto changedNode = selected();
    changedNode.insert(key,value); // Undefined restores inheritance.
    const bool agent = selection_.startsWith("agent:");
    if (!agent && routeId_ == "fallback") draft_.insert("fallback",changedNode);
    else {
        const QString field = agent ? "nodes" : "routes";
        auto items=draft_.value(field).toArray();
        const int i=indexOf(items,agent ? agentId_ : routeId_);
        if (i<0) return;
        items.replace(i,changedNode); draft_.insert(field,items);
    }
    changed();
}
void WorkflowDesigner::changed() {
    save_->setEnabled(saved_!=draft_);
    version_->setText(saved_==draft_ ? "已保存" : "未保存  ·  所有项目");
    debounce_->start();
}
void WorkflowDesigner::inspect() {
    if (auto *old = inspector_->takeWidget()) { old->hide(); old->deleteLater(); }
    auto *panel = new QWidget;
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(10,3,8,6); layout->setSpacing(8);
    if (selection_.startsWith("route:")) routeFields(layout);
    else if (selection_.startsWith("agent:")) agentFields(layout);
    else stepFields(layout);
    label(layout,"实际可用能力",true);
    effective_=label(layout, ""); effective_->setObjectName("effectiveTools");
    effective_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    updateEffective();
    layout->addStretch();
    inspector_->setWidget(panel);
}
void WorkflowDesigner::routeFields(QVBoxLayout *layout) {
    const bool fallback = routeId_ == "fallback";
    const auto data = selected();
    auto *head = line(layout); label(head, fallback ? "兜底分支" : "分支条件",true);
    head->addStretch();
    if (!fallback) {
        auto *enabled = new QCheckBox("启用"); enabled->setChecked(data.value("enabled").toBool(true));
        head->addWidget(enabled); connect(enabled,&QCheckBox::toggled,this,[this](bool on){setField("enabled",on);});
    }
    auto *name = new QLineEdit(data.value("name").toString(fallback ? "其他请求" : ""));
    name->setMaxLength(80); name->setObjectName("routeName"); layout->addWidget(name);
    connect(name,&QLineEdit::textEdited,this,[this](const QString &v){setField("name",v);});
    if (fallback) label(layout,"前面的分支均未命中时执行。可让模型直接回答或先向用户澄清。");
    else {
        auto *controls=line(layout);
        auto *trigger = new QComboBox;
        trigger->addItem("所有触发","any"); trigger->addItem("仅对话","chat"); trigger->addItem("仅定时","schedule");
        trigger->setCurrentIndex(qMax(0,trigger->findData(data.value("trigger").toString())));
        controls->addWidget(trigger,1);
        connect(trigger,&QComboBox::activated,this,[this,trigger]{setField("trigger",trigger->currentData().toString());});
        const auto routes=draft_.value("routes").toArray();
        const int index=indexOf(routes,routeId_);
        for (int d : {-1,1,0}) {
            auto *b=button(controls,d==0 ? "删除" : d<0 ? "前移" : "后移");
            b->setEnabled(index+d>=0 && index+d<routes.size());
            connect(b,&QPushButton::clicked,this,[this,d]{arrange(true,d);});
        }
        label(layout,"包含任一关键词（逗号或换行分隔）");
        QStringList words;
        for (const auto &v : data.value("keywords").toArray()) words << v.toString();
        auto *keys=new QPlainTextEdit(words.join("，")); keys->setObjectName("routeKeywords");
        keys->setFixedHeight(76); keys->setPlaceholderText("留空将匹配此触发方式的所有输入");
        layout->addWidget(keys);
        connect(keys,&QPlainTextEdit::textChanged,this,[this,keys]{
            QJsonArray values;
            for (const QString &word : keys->toPlainText().split(QRegularExpression("[,，、\\n]")))
                if (!word.trimmed().isEmpty() && !values.contains(word.trimmed())) values.append(word.trimmed());
            setField("keywords",values);
        });
        label(layout,"按顺序命中首个分支，忽略英文大小写。留空将匹配所有符合触发方式的输入。");
    }
    connect(button(layout,data.contains("agentIds") ? QString("指定 %1 位智能体…").arg(data.value("agentIds").toArray().size())
                : "智能体  ·  全部启用项…","branchAgents"),&QPushButton::clicked,this,[this]{editSelection(true);});
    connect(button(layout,data.contains("capabilityIds") ? QString("限定 %1 项能力…").arg(data.value("capabilityIds").toArray().size())
                : "分支能力  ·  继承全部…","branchCapabilities"),&QPushButton::clicked,this,[this]{editSelection(false);});
    label(layout,"分支提示词");
    auto *prompt = new QPlainTextEdit(data.value("prompt").toString());
    prompt->setFixedHeight(92); prompt->setPlaceholderText("告诉智能体本分支的目标和处理方式");
    layout->addWidget(prompt);
    connect(prompt,&QPlainTextEdit::textChanged,this,[this,prompt]{setField("prompt",prompt->toPlainText());});
}
void WorkflowDesigner::agentFields(QVBoxLayout *layout) {
    const auto node = selected();
    auto *head=line(layout); label(head,"智能体",true); head->addStretch();
    auto *enabled=new QCheckBox("启用"); enabled->setChecked(node.value("enabled").toBool(true)); head->addWidget(enabled);
    connect(enabled,&QCheckBox::toggled,this,[this](bool v){setField("enabled",v);});
    auto *name=new QLineEdit(node.value("name").toString()); name->setMaxLength(80); name->setObjectName("agentName");
    layout->addWidget(name); connect(name,&QLineEdit::textEdited,this,[this](const QString &v){setField("name",v);});
    auto *row=line(layout);
    const auto nodes=ordered(draft_);
    const int index=indexOf(nodes,agentId_);
    for (int d : {-1,1,0}) {
        auto *b=button(row,d==0 ? "删除" : d<0 ? "前移" : "后移");
        b->setEnabled(d==0 ? nodes.size()>3 : index+d>0 && index+d<nodes.size()-1);
        connect(b,&QPushButton::clicked,this,[this,d]{arrange(false,d);});
    }
    label(layout,"顺序和配置在引用此智能体的分支间共享。");
    auto *models = new QComboBox;
    models->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    models->addItem("继承会话模型","");
    for (const auto &v : providers_) {
        const auto p=v.toObject();
        if (p.value("enabled").toBool(true) || p.value("id")==node.value("providerId"))
            models->addItem(p.value("name").toString()+" · "+p.value("model").toString()
                     +(p.value("enabled").toBool(true) ? "" : "（停用）"),p.value("id").toString());
    }
    models->setCurrentIndex(models->findData(node.value("providerId").toString()));
    layout->addWidget(models);
    connect(models,&QComboBox::activated,this,[this,models]{ setField("providerId",models->currentData().toString()); });
    auto *tools = new QCheckBox("允许调用工具与资料源");
    tools->setChecked(node.value("tools").toBool()); layout->addWidget(tools);
    auto *pick = button(layout,node.contains("capabilityIds") ? QString("指定 %1 项能力…").arg(node.value("capabilityIds").toArray().size())
                       : "智能体能力  ·  继承全部…","agentCapabilitiesButton");
    pick->setEnabled(tools->isChecked());
    connect(tools,&QCheckBox::toggled,this,[this,pick](bool v){setField("tools",v); pick->setEnabled(v);});
    connect(pick,&QPushButton::clicked,this,[this]{editSelection(false);});
    label(layout,"系统指令");
    auto *prompt = new QPlainTextEdit(node.value("prompt").toString()); prompt->setFixedHeight(142);
    prompt->setPlaceholderText("职责、验证方式和交接要求"); layout->addWidget(prompt);
    connect(prompt,&QPlainTextEdit::textChanged,this,[this,prompt]{setField("prompt",prompt->toPlainText());});
    connect(button(layout,"查看此分支的分配"),&QPushButton::clicked,this,[this]{choose("route:"+routeId_);});
}

void WorkflowDesigner::stepFields(QVBoxLayout *layout) {
    label(layout,"步骤指引",true);
    auto *stage=new QComboBox; stage->setObjectName("workflowStage");
    for (const auto &[key,name] : stages) stage->addItem(name,key);
    stage->setCurrentIndex(qMax(0,stage->findData(selection_)));
    layout->addWidget(stage);
    connect(stage,&QComboBox::activated,this,[this,stage]{choose(stage->currentData().toString());});
    const QHash<QString,QString> help{
        {"start","对话和定时任务都按触发时的工作流运行。途中补充指令沿用原路径。"},
        {"route","点上方各分支修改实际匹配条件。此处仅设置模型收到任务后的理解方式。"},
        {"model","模型读取用户问题、项目上下文、前序结论和可用工具，决定回答、提问或操作。"},
        {"ask","只有已分配提问工具时，模型才能暂停并等待回答。"},
        {"inspect","可为公开搜索、内部资料、项目代码指定优先顺序。"},
        {"tool","点击分支或智能体可改变能力范围。模型只能选择两者均授权且已启用的能力。"},
        {"approval","后端按实际风险、会话授权和文件锁判断是否暂停。被拒绝时将结果返回模型。文字指引不能放宽授权。"},
        {"execute","后端执行工具并将输出、错误或拒绝记录返回模型。后台任务返回任务编号。"},
        {"judge","工具结果返回后，模型决定继续调查、换方法或作答。没有固定调用次数上限。"},
        {"retry","可说明遇到网络超时或验证未通过时如何调整，避免重复失败。"},
        {"finish","当前智能体在没有待处理的调用或补充时结束。结论交给下一位，最后一位回复用户。"}
    };
    label(layout,help.value(selection_));
    label(layout,"模型指引  ·  所有分支共享");
    auto *rule=new QPlainTextEdit(draft_.value("rules").toObject().value(selection_).toString());
    rule->setObjectName("workflowRule"); rule->setFixedHeight(150);
    rule->setPlaceholderText("填写补充指引，最多 1500 字。留空沿用基础提示词。");
    layout->addWidget(rule);
    connect(rule,&QPlainTextEdit::textChanged,this,[this,rule,id=selection_]{
        auto rules=draft_.value("rules").toObject();
        if (rule->toPlainText().trimmed().isEmpty()) rules.remove(id); else rules.insert(id,rule->toPlainText());
        draft_.insert("rules",rules); changed();
    });
    connect(button(layout,"修改分支分配"),&QPushButton::clicked,this,[this]{choose("route:"+routeId_);});
    if (selection_=="tool" && !agentId_.isEmpty()) {
        connect(button(layout,"选择此分支的能力…"),&QPushButton::clicked,this,[this]{
            choose("route:"+routeId_); editSelection(false);
        });
        connect(button(layout,"选择此智能体的能力…"),&QPushButton::clicked,this,[this]{
            choose("agent:"+agentId_); editSelection(false);
        });
    } else if (!agentId_.isEmpty())
        connect(button(layout,"修改智能体与权限"),&QPushButton::clicked,this,[this]{choose("agent:"+agentId_);});
}
void WorkflowDesigner::editSelection(bool agents) {
    const QString key=agents ? "agentIds" : "capabilityIds";
    const auto node=selected();
    const auto selectedIds=node.value(key).toArray();
    QDialog dialog(this); dialog.setWindowTitle(agents ? "分配智能体" : "选择能力");
    dialog.resize(485,535);
    auto *layout=new QVBoxLayout(&dialog);
    label(layout,agents ? "运行时按工作流顺序交接。停用的智能体会被跳过。"
                       : "资源启用且同时获得分支和智能体授权才能使用。指定为空时仅调用模型。");
    auto *inherit=new QCheckBox(agents ? "使用所有已启用的智能体，包括以后新增的智能体" : "继承全部已启用能力，包括以后新增的能力");
    inherit->setObjectName("inheritSelection");
    inherit->setChecked(!node.contains(key)); layout->addWidget(inherit);
    auto *list = new QListWidget; layout->addWidget(list,1);
    list->setObjectName("workflowChoices");
    const auto append=[&](QString id, QString name) {
        auto *item=new QListWidgetItem(name,list); item->setData(Qt::UserRole,id);
        item->setCheckState(inherit->isChecked() || selectedIds.contains(id) ? Qt::Checked : Qt::Unchecked);
    };
    if (agents) {
        for (const auto &v : ordered(draft_)) {
            const auto a=v.toObject();
            if (a.value("type")=="agent") append(a.value("id").toString(),a.value("name").toString()+(a.value("enabled").toBool(true) ? "" : "（停用）"));
        }
    } else {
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
    setField(key,inherit->isChecked() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(picks));
    choose(selection_);
}
void WorkflowDesigner::replaceAgents(const QJsonArray &nodes) {
    QJsonArray edges, updated;
    for (int i=0;i<nodes.size();++i) {
        auto node=nodes.at(i).toObject();
        node.insert("x",40+270*i); node.insert("y",120);
        if (i>0) edges.append(QJsonObject{{"from",nodes.at(i-1).toObject().value("id")},{"to",node.value("id")}});
        updated.append(node);
    }
    draft_.insert("nodes",updated); draft_.insert("edges",edges);
}
void WorkflowDesigner::arrange(bool branch,int direction) {
    auto nodes=branch ? draft_.value("routes").toArray() : ordered(draft_);
    const int i=indexOf(nodes,branch ? routeId_ : agentId_);
    if (i<0) return;
    if (direction==0) {
        if (!branch) {
            auto paths=draft_.value("routes").toArray(); paths.append(draft_.value("fallback"));
            for (const auto &v : paths) if (v.toObject().value("agentIds").toArray().contains(agentId_)) {
                QMessageBox::information(this,"智能体正在使用","请先在分支「"+v.toObject().value("name").toString("其他请求")+"」取消对此智能体的指定。"); return;
            }
        }
        nodes.removeAt(i);
    } else {
        const auto value=nodes.takeAt(i); nodes.insert(i+direction,value);
    }
    if (branch) draft_.insert("routes",nodes); else replaceAgents(nodes);
    choose(direction ? selection_ : "route:"+(branch ? "fallback" : routeId_));
}
void WorkflowDesigner::add(bool branch) {
    auto items=branch ? draft_.value("routes").toArray() : ordered(draft_);
    if ((branch && items.size()>=64) || (!branch && items.size()>=10)) {
        QMessageBox::information(this,"数量限制",branch ? "最多支持 64 个分支" : "最多支持 8 位智能体"); return;
    }
    const auto id=makeId(branch ? "branch-" : "agent-");
    if (branch) {
        items.append(QJsonObject{{"id",id},{"name","新分支"},{"trigger","any"},{"enabled",false},
                                {"keywords",QJsonArray{}},{"prompt",""}});
        draft_.insert("routes",items);
    } else {
        items.insert(items.size()-1,QJsonObject{{"id",id},{"type","agent"},{"tools",false},
            {"name",QString("智能体 %1").arg(items.size()-1)},{"prompt",""},{"providerId",""},{"enabled",true}});
        replaceAgents(items);
    }
    choose((branch ? "route:" : "agent:")+id);
}
void WorkflowDesigner::useTemplate() {
    if (QMessageBox::question(this,"三步协作",
        "将草稿中的智能体替换为规划、实施和验证三位，并将所有分支分配给这三位。保留分支条件和分支能力限制。每轮将产生多次模型调用。",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
    const auto old=ordered(draft_);
    if (old.size()<3) return;
    QJsonArray nodes{old.first()};
    for (const auto &[name,prompt] : Entries{{"规划","理解用户需求，核对资料和约束，给出可验证的计划。"},
        {"实施","依据前序结论执行获授权的任务，记录结果并说明待验证的内容。"},{"验证","根据原始目标和执行证据检查结果，向用户交付答案并列出限制。"}}) {
        nodes.append(QJsonObject{{"id",makeId("agent-")},{"type","agent"},{"name",name},
                                {"prompt",prompt},{"providerId",""},{"tools",true},{"enabled",true}});
    }
    nodes.append(old.last()); replaceAgents(nodes);
    auto routes=draft_.value("routes").toArray();
    for (int i=0;i<routes.size();++i) {
        auto r=routes.at(i).toObject(); r.remove("agentIds"); routes.replace(i,r);
    }
    draft_.insert("routes",routes);
    if (draft_.contains("fallback")) {
        auto fallback=draft_.value("fallback").toObject(); fallback.remove("agentIds"); draft_.insert("fallback",fallback);
    }
    choose("agent:"+nodes.at(1).toObject().value("id").toString());
}
void WorkflowDesigner::save() {
    if (draft_==saved_) return;
    debounce_->stop();
    const auto reply=backend_.call("saveGlobalWorkflow",{{"definition",draft_},{"expectedRevision",saved_.value("revision")}});
    if (!reply.value("ok").toBool()) {
        QMessageBox::warning(this,"保存失败",reply.value("error").toString()); return;
    }
    saved_=draft_=reply.value("result").toObject();
    legacyNotice_->hide();
    choose(selection_);
    summary_->setText("已保存。所有项目的新回合将使用此工作流，运行中及历史回合仍使用原版本。");
}
