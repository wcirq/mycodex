#include "mainwindow.hpp"
#include "theme.hpp"
#include "workflow_editor.hpp"
#include "workflow_designer.hpp"
#include "capability_dialog.hpp"
#include "conversation_view.hpp"
#include "chat_controls.hpp"
#include "workbench_icons.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QClipboard>
#include <QAbstractTextDocumentLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFile>
#include <QBuffer>
#include <QGuiApplication>
#include <QScreen>
#include <QMimeData>
#include <QMimeDatabase>
#include <QImage>
#include <QIcon>
#include <QPixmap>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QCoreApplication>
#include <QFileInfo>
#include <QPushButton>
#include <QScrollBar>
#include <QScrollArea>
#include <QStackedWidget>
#include <QResizeEvent>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTabBar>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>

class MainWindow::AttachmentComposer final : public QPlainTextEdit {
    QString hint_;
    void updateHint() {
        setPlaceholderText(isComposing() ? QString() : hint_);
    }
public:
    using QPlainTextEdit::QPlainTextEdit;
    std::function<void(const QString &)> onFile;
    std::function<void(const QByteArray &)> onImage;
    void setHint(const QString &hint) {
        hint_ = hint;
        updateHint();
    }
    bool isComposing() const {
        // Qt stores uncommitted IME text in the layout, outside the document.
        const auto *layout = textCursor().block().layout();
        return layout && !layout->preeditAreaText().isEmpty();
    }
protected:
    void inputMethodEvent(QInputMethodEvent *event) override {
        QPlainTextEdit::inputMethodEvent(event);
        updateHint();
    }
    void focusOutEvent(QFocusEvent *event) override {
        QPlainTextEdit::focusOutEvent(event);
        updateHint();
    }
    void insertFromMimeData(const QMimeData *source) override {
        if (source->hasUrls()) {
            bool handled = false;
            for (const QUrl &url : source->urls()) if (url.isLocalFile()) {
                if (onFile) onFile(url.toLocalFile());
                handled = true;
            }
            if (handled) return;
        }
        if (source->hasImage()) {
            const QImage image = qvariant_cast<QImage>(source->imageData());
            QByteArray bytes;
            QBuffer buffer(&bytes);
            if (!image.isNull() && buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG")) {
                if (onImage) onImage(bytes);
                return;
            }
        }
        QPlainTextEdit::insertFromMimeData(source);
    }
};
namespace {
constexpr int projectPathRole = Qt::UserRole + 4;
QString diffText(const QString &before, const QString &after) {
    const QStringList a = before.split('\n'), b = after.split('\n');
    if (a.size() > 400 || b.size() > 400)
        return "文件较大，显示完整前后内容：\n--- 修改前 ---\n" + before + "\n+++ 修改后 +++\n" + after;
    const int n = a.size(), m = b.size();
    QVector<QVector<int>> lcs(n + 1, QVector<int>(m + 1));
    for (int i = n - 1; i >= 0; --i)
        for (int j = m - 1; j >= 0; --j)
            lcs[i][j] = a[i] == b[j] ? 1 + lcs[i + 1][j + 1] : qMax(lcs[i + 1][j], lcs[i][j + 1]);
    QStringList lines; lines << "--- 修改前" << "+++ 修改后";
    int i = 0, j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && a[i] == b[j]) { lines << "  " + a[i]; ++i; ++j; }
        else if (i < n && (j == m || lcs[i + 1][j] >= lcs[i][j + 1])) lines << "- " + a[i++];
        else lines << "+ " + b[j++];
    }
    return lines.join('\n');
}
bool damagedOutput(const QString &value) {
    if (value.isEmpty()) return false;
    int bad = 0;
    for (const QChar character : value) {
        const auto category = character.category();
        if (character == QChar::ReplacementCharacter || character == QChar::Null
            || (category == QChar::Other_Control && character != '\n' && character != '\r' && character != '\t')
            || category == QChar::Other_PrivateUse || category == QChar::Other_NotAssigned)
            ++bad;
    }
    return bad >= 2 && (bad >= 8 || bad * 100 >= value.size());
}
QString safeOutput(const QString &value) {
    return damagedOutput(value) ? QStringLiteral("历史输出包含乱码或二进制内容，原文已隐藏。") : value;
}
QString oneLine(QString value, int limit = 96) {
    value.replace('\r', ' ').replace('\n', ' ');
    value = value.simplified();
    return value.size() > limit ? value.left(limit) + QStringLiteral("…") : value;
}
QString toolLabel(const QJsonObject &data) {
    const QString name = data.value("name").toString();
    const QJsonObject args = data.value("arguments").toObject();
    if (name == "list_files") return QStringLiteral("列出项目文件");
    if (name == "read_file") return QStringLiteral("读取 ") + args.value("path").toString();
    if (name == "search_code") return QStringLiteral("搜索代码：") + oneLine(args.value("query").toString(), 52);
    if (name == "write_file" || name == "apply_patch") return QStringLiteral("编辑 ") + args.value("path").toString();
    if (name == "run_command") return QStringLiteral("运行命令：") + oneLine(args.value("command").toString(), 66);
    if (name == "start_background_job") return QStringLiteral("启动后台任务：") + oneLine(args.value("title").toString(), 66);
    if (name == "ask_user") return QStringLiteral("向用户提问");
    if (!data.value("sourceName").toString().isEmpty())
        return data.value("sourceName").toString() + "  " + oneLine(args.value("query").toString(),52);
    return name.isEmpty() ? QStringLiteral("工具操作") : name;
}
}

MainWindow::MainWindow(BackendClient &backend, QWidget *parent) : QMainWindow(parent), backend_(backend) {
    setWindowTitle("编程工作台"); resize(1320, 850); setMinimumSize(840, 580);
    ThemeManager::instance();

    auto *root = new QWidget(this); root->setObjectName("root");
    auto *outer = new QVBoxLayout(root); outer->setContentsMargins(0, 0, 0, 0); outer->setSpacing(0);
    auto *split = new QSplitter(Qt::Horizontal, root); split->setChildrenCollapsible(false);
    split->setHandleWidth(1);
    outer->addWidget(split);


    auto *left = sidebar_ = new QWidget(split); left->setObjectName("sidebar");
    auto *leftLayout = new QVBoxLayout(left); leftLayout->setContentsMargins(12,14,12,12); leftLayout->setSpacing(9);
    const auto glyph=[](QAbstractButton *b, const char *icon, const char *tip=nullptr) {
        b->setProperty("glyph",icon); b->setProperty("subtle",true);
        b->setCursor(Qt::PointingHandCursor); b->setIconSize(QSize(18,18));
        if (tip) { b->setToolTip(tip); b->setAccessibleName(tip); }
    };
    auto *branding=new QHBoxLayout;
    auto *logo=new QLabel(left); logo->setPixmap(WorkbenchIcons::icon("brand",chat::ink()).pixmap(30,30));
    auto *brand=new QLabel("编程工作台",left); brand->setObjectName("brandTitle");
    branding->setContentsMargins(5,0,0,6); branding->setSpacing(9);
    branding->addWidget(logo); branding->addWidget(brand,1);
    auto *collapse=new QPushButton(left); glyph(collapse,"panel","收起侧边栏  Ctrl+B");
    collapse->setObjectName("collapseSidebar"); branding->addWidget(collapse);
    leftLayout->addLayout(branding);
    auto *sessionButton = new QPushButton("  新对话", left);
    sessionButton->setObjectName("newChat"); glyph(sessionButton,"compose","新建对话  Ctrl+N");
    sessionButton->setFixedHeight(40);
    auto *createLayout=new QHBoxLayout(sessionButton); createLayout->setContentsMargins(0,0,11,0);
    auto *newHint=new QLabel("Ctrl N",sessionButton); newHint->setObjectName("newHint");
    newHint->setAttribute(Qt::WA_TransparentForMouseEvents); createLayout->addStretch(); createLayout->addWidget(newHint);
    leftLayout->addWidget(sessionButton);
    search_=new QLineEdit(left); search_->setObjectName("sessionSearch"); search_->setClearButtonEnabled(true);
    search_->setPlaceholderText("搜索项目、路径或对话"); search_->setToolTip("筛选项目名称、目录路径或会话标题  Ctrl+K");
    search_->setTextMargins(4,0,0,0); search_->setFixedHeight(36);
    auto *searchAction=search_->addAction(WorkbenchIcons::icon("search",chat::muted()),QLineEdit::LeadingPosition);
    searchAction->setObjectName("searchGlyph");
    leftLayout->addWidget(search_); leftLayout->addSpacing(5);
    auto *tabs=tabs_=new QTabWidget(left); tabs->setObjectName("sidebarTabs");
    tabs->setDocumentMode(false); tabs->tabBar()->setDrawBase(false); tabs->tabBar()->setExpanding(false);
    navigation_ = new chat::Navigation(tabs); navigation_->setObjectName("navigation");
    files_ = new QListWidget(tabs); schedules_ = new QListWidget(tabs);
    files_->setObjectName("projectFiles"); schedules_->setObjectName("schedules");
    tabs->addTab(navigation_,"项目"); tabs->addTab(files_,"文件"); tabs->addTab(schedules_,"定时");
    auto *openButton = new QPushButton(tabs); glyph(openButton,"folderPlus","添加项目目录");
    openButton->setObjectName("addProjectButton"); tabs->setCornerWidget(openButton);
    leftLayout->addWidget(tabs,1);
    taskCount_=new QLabel(left); taskCount_->setObjectName("taskCount"); taskCount_->hide();
    leftLayout->addWidget(taskCount_);
    auto *divider=new QFrame(left); divider->setObjectName("rule"); divider->setFixedHeight(1);
    leftLayout->addWidget(divider);
    auto *foot=new QHBoxLayout;
    auto *scheduleButton=new QPushButton(" 定时任务",left); glyph(scheduleButton,"clock","新建定时任务");
    foot->addWidget(scheduleButton); foot->addStretch();
    auto *settingsButton=new QToolButton(left); settingsButton->setText(" 设置");
    settingsButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    settingsButton->setObjectName("settingsButton"); glyph(settingsButton,"settings","设置");
    foot->addWidget(settingsButton); leftLayout->addLayout(foot);
    split->addWidget(left);
    auto *middle=new QWidget(split); middle->setObjectName("content");
    auto *workspace=new QVBoxLayout(middle); workspace->setContentsMargins(0,0,0,0); workspace->setSpacing(0);
    auto *header=new QHBoxLayout; header->setContentsMargins(18,11,18,11); header->setSpacing(7);
    expandSidebar_=new QPushButton(middle); glyph(expandSidebar_,"panel","展开侧边栏  Ctrl+B");
    expandSidebar_->setObjectName("expandSidebar"); expandSidebar_->hide(); header->addWidget(expandSidebar_);
    projectCrumb_=new QLabel(middle); projectCrumb_->setObjectName("projectCrumb");
    projectCrumb_->setTextFormat(Qt::PlainText); header->addWidget(projectCrumb_);
    conversationTitle_ = new chat::Title(middle); conversationTitle_->setObjectName("conversationTitle");
    conversationTitle_->setMinimumWidth(70); header->addWidget(conversationTitle_,1);
    auto *workflowButton=new QPushButton(" 工作流",middle); workflowButton->setObjectName("workflowButton");
    glyph(workflowButton,"workflow","编辑工作流节点、连线和模型判断条件，保存后用于所有项目的新回合");
    auto *resourcesButton=new QPushButton(" 能力中心",middle); resourcesButton->setObjectName("resourceCenterButton");
    glyph(resourcesButton,"blocks","管理模型连接、智能体、知识库、向量库、MCP、Skills 和工具");
    header->addWidget(workflowButton); header->addWidget(resourcesButton);
    workspace->addLayout(header);
    auto *line=new QFrame(middle); line->setObjectName("rule"); line->setFixedHeight(1); workspace->addWidget(line);
    auto *column=new QWidget(middle); column->setMaximumWidth(918);
    column->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    auto *center=new QHBoxLayout; center->setContentsMargins(0,0,0,0); center->setSpacing(0);
    center->addStretch(1); center->addWidget(column,1000); center->addStretch(1);
    workspace->addLayout(center,1);
    auto *middleLayout=new QVBoxLayout(column);
    middleLayout->setContentsMargins(16,0,16,10); middleLayout->setSpacing(9);
    settingsButton->setPopupMode(QToolButton::InstantPopup);
    auto *settingsMenu=new QMenu(settingsButton); settingsMenu->setObjectName("appSettingsMenu");
    auto *promptAction = settingsMenu->addAction("系统提示词与规则");
    auto *runtimeAction = settingsMenu->addAction("运行目录与基础工具");
    settingsMenu->addSeparator();
    auto *appearanceMenu = settingsMenu->addMenu("外观");
    auto *themeGroup = new QActionGroup(appearanceMenu); themeGroup->setExclusive(true);
    auto *themeSystemAction = appearanceMenu->addAction("跟随系统");
    auto *themeDarkAction = appearanceMenu->addAction("深色");
    auto *themeLightAction = appearanceMenu->addAction("浅色");
    themeSystemAction->setObjectName("themeSystemAction");
    themeDarkAction->setObjectName("themeDarkAction");
    themeLightAction->setObjectName("themeLightAction");
    for (QAction *action : {themeSystemAction, themeDarkAction, themeLightAction}) {
        action->setCheckable(true); themeGroup->addAction(action);
    }
    const auto updateThemeChecks = [themeSystemAction, themeDarkAction, themeLightAction]() {
        const ThemeMode mode = ThemeManager::instance().mode();
        themeSystemAction->setChecked(mode == ThemeMode::System);
        themeDarkAction->setChecked(mode == ThemeMode::Dark);
        themeLightAction->setChecked(mode == ThemeMode::Light);
    };
    updateThemeChecks();

    settingsButton->setMenu(settingsMenu);
    pages_=new QStackedWidget(column); pages_->setObjectName("conversationPages");
    // Let the transcript yield space to a pending approval, even when the
    // hidden welcome page has a larger minimum size.
    pages_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);
    pages_->setMinimumHeight(32);
    chat_=new ConversationView(pages_); pages_->addWidget(chat_);
    welcome_=new QWidget(pages_); welcome_->setObjectName("emptyConversation");
    welcome_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    auto *intro=new QVBoxLayout(welcome_); intro->setSpacing(14);
    intro->setContentsMargins(8,12,8,12); intro->addStretch(5);
    auto *mark=new QLabel(welcome_); mark->setPixmap(WorkbenchIcons::icon("brand",chat::ink()).pixmap(54,54));
    intro->addWidget(mark,0,Qt::AlignHCenter);
    welcomeTitle_=new QLabel(welcome_); welcomeTitle_->setObjectName("welcomeTitle");
    welcomeTitle_->setTextFormat(Qt::PlainText); welcomeTitle_->setAlignment(Qt::AlignCenter);
    welcomeText_=new QLabel(welcome_); welcomeText_->setObjectName("welcomeText");
    welcomeText_->setTextFormat(Qt::PlainText); welcomeText_->setWordWrap(true); welcomeText_->setAlignment(Qt::AlignCenter);
    intro->addWidget(welcomeTitle_); intro->addWidget(welcomeText_);
    intro->addSpacing(5);
    setupButton_=new QPushButton(welcome_); setupButton_->setObjectName("setupButton");
    setupButton_->setCursor(Qt::PointingHandCursor);
    intro->addWidget(setupButton_,0,Qt::AlignHCenter);
    suggestions_=new QWidget(welcome_);
    auto *examples=new QHBoxLayout(suggestions_); examples->setContentsMargins(0,0,0,0); examples->setSpacing(10);
    const auto suggest=[&](const char *icon,const QString &caption,const QString &prompt) {
        auto *b=new QPushButton(" "+caption,suggestions_); glyph(b,icon); b->setProperty("example",true);
        b->setToolTip(prompt); b->setObjectName("starter_"+QString::fromLatin1(icon));
        examples->addWidget(b);
        connect(b,&QPushButton::clicked,this,[this,prompt]{
            if (!composer_->toPlainText().trimmed().isEmpty()) composer_->insertPlainText("\n");
            composer_->insertPlainText(prompt); composer_->setFocus();
        });
    };
    suggest("code","理解项目","请先阅读这个项目，说明代码结构、主要功能和启动方式。");
    suggest("files","整理文件","请查看当前目录，给出文件整理方案，先不要移动或删除文件。");
    suggest("globe","检索资料","请帮我查找可靠资料，整理要点并附上来源链接。\n主题：");
    intro->addWidget(suggestions_,0,Qt::AlignHCenter); intro->addStretch(4);
    pages_->addWidget(welcome_); middleLayout->addWidget(pages_,1);
    connect(setupButton_,&QPushButton::clicked,this,[this]{
        if (providerCombo_->currentIndex()<0) openCapabilities(true); else addProject();
    });
    reviewPanel_ = new QWidget(middle); reviewPanel_->setObjectName("reviewPanel");
    reviewPanel_->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Minimum);
    auto *reviewLayout = new QVBoxLayout(reviewPanel_); reviewLayout->setContentsMargins(14, 12, 14, 12); reviewLayout->setSpacing(8);
    reviewTitle_ = new QLabel("等待确认", reviewPanel_); reviewTitle_->setObjectName("reviewTitle");
    reviewTitle_->setTextFormat(Qt::PlainText);
    reviewTitle_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    reviewTitle_->setStyleSheet("font-size:14px;font-weight:650;");
    reviewLayout->addWidget(reviewTitle_);
    review_ = new QPlainTextEdit(reviewPanel_); review_->setObjectName("reviewDetails");
    review_->setReadOnly(true);
    QFont mono("Cascadia Code"); mono.setStyleHint(QFont::Monospace); mono.setPointSize(10); review_->setFont(mono);
    reviewLayout->addWidget(review_);
    answerBox_ = new QComboBox(reviewPanel_); answerBox_->setEditable(true); answerBox_->setInsertPolicy(QComboBox::NoInsert);
    answerBox_->setPlaceholderText("输入回答或选择选项"); answerBox_->hide(); reviewLayout->addWidget(answerBox_);
    approvalScopeHint_ = new QLabel("批准一次只执行当前操作；自动批准只覆盖授权范围内的后续操作。", reviewPanel_);
    approvalScopeHint_->setObjectName("approvalScopeHint");
    approvalScopeHint_->setWordWrap(true); approvalScopeHint_->setStyleSheet("font-size:12px;");
    reviewLayout->addWidget(approvalScopeHint_);
    auto *reviewActions = new QHBoxLayout; reviewActions->setSpacing(5); reviewActions->addStretch();
    rejectButton_ = new QPushButton("拒绝", reviewPanel_);
    approveButton_ = new QPushButton("批准一次", reviewPanel_);
    approveTurnButton_ = new QPushButton("本次回答自动批准", reviewPanel_);
    approveTurnButton_->setObjectName("approveTurnButton");
    approveSessionButton_ = new QPushButton("本会话自动批准", reviewPanel_);
    approveSessionButton_->setObjectName("approveSessionButton");
    approveButton_->setProperty("primary", true);
    approveAllSessionButton_ = new QPushButton("本会话后续免审批", reviewPanel_);
    approveAllSessionButton_->setObjectName("approveAllSessionButton");
    reviewActions->addWidget(rejectButton_); reviewActions->addWidget(approveButton_);
    reviewActions->addWidget(approveTurnButton_); reviewActions->addWidget(approveSessionButton_);
    reviewActions->addWidget(approveAllSessionButton_);
    reviewLayout->addLayout(reviewActions); middleLayout->addWidget(reviewPanel_);


    auto *composerCard = new QWidget(column); composerCard->setObjectName("composerCard");
    auto *composerLayout = new QVBoxLayout(composerCard); composerLayout->setContentsMargins(12,11,12,10); composerLayout->setSpacing(6);
    attachmentScroll_=new QScrollArea(composerCard); attachmentScroll_->setObjectName("attachmentScroll");
    attachmentScroll_->setFrameShape(QFrame::NoFrame); attachmentScroll_->setFixedHeight(68);
    attachmentScroll_->setWidgetResizable(true); attachmentScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    attachmentStrip_ = new QWidget(attachmentScroll_); attachmentStrip_->setObjectName("attachmentStrip");
    attachmentScroll_->setWidget(attachmentStrip_); attachmentScroll_->hide(); composerLayout->addWidget(attachmentScroll_);
    attachmentWarning_ = new QLabel(composerCard);
    attachmentWarning_->setObjectName("attachmentWarning"); attachmentWarning_->setTextFormat(Qt::PlainText);
    attachmentWarning_->setWordWrap(true);
    attachmentWarning_->setVisible(false); composerLayout->addWidget(attachmentWarning_);
    auto *attachmentComposer = new AttachmentComposer(composerCard);
    attachmentComposer->onFile = [this](const QString &path) { stageFile(path); };
    attachmentComposer->onImage = [this](const QByteArray &bytes) { stageImage(bytes); };
    composer_ = attachmentComposer; composer_->setObjectName("composer");
    composer_->setFixedHeight(57); composer_->setFrameShape(QFrame::NoFrame);
    composer_->setAccessibleName("消息输入框");
    composer_->setStyleSheet("background:transparent;border:0;padding:3px 5px;font-size:15px;");
    composerLayout->addWidget(composer_);
    auto *composerActions = new QHBoxLayout; composerActions->setSpacing(3);
    attachButton_ = new QPushButton(composerCard); glyph(attachButton_,"paperclip","添加附件");
    attachButton_->setObjectName("attachButton"); composerActions->addWidget(attachButton_);
    screenshotButton_ = new QPushButton(composerCard); glyph(screenshotButton_,"screenshot","截图");
    screenshotButton_->setObjectName("screenshotButton"); composerActions->addWidget(screenshotButton_);
    approvalMode_ = new chat::Picker(composerCard);
    approvalMode_->setAccessibleName("审批范围");
    approvalMode_->setObjectName("approvalMode");
    approvalMode_->addItem("按风险审批", 0);
    approvalMode_->addItem("本次回答自动批准", 1);
    approvalMode_->addItem("本会话自动批准", 2);
    approvalMode_->addItem("本会话全部免审批", 3);
    approvalMode_->setToolTip("相同命令按程序名匹配，与参数无关。本会话全部免审批覆盖一般命令、项目外访问、删除移动和并行冲突；涉及系统或软件关键文件的破坏性操作仍需三次确认，模型提问仍需回答。选按风险审批可关闭会话授权。");
    composerActions->addWidget(approvalMode_);

    composerActions->addSpacing(3);
    composerActions->addStretch(1);
    providerCombo_=new chat::Picker(composerCard,true); providerCombo_->setObjectName("providerPicker");
    providerCombo_->setAccessibleName("切换模型");
    composerActions->addWidget(providerCombo_,4);
    modelSettingsButton_=new QPushButton("连接模型",composerCard); glyph(modelSettingsButton_,"model","在能力中心配置模型");
    modelSettingsButton_->setObjectName("linkModelButton"); composerActions->addWidget(modelSettingsButton_);
    cancelButton_=new QPushButton(" 停止",composerCard); glyph(cancelButton_,"stop","停止本轮任务");
    cancelButton_->setObjectName("cancelButton"); composerActions->addWidget(cancelButton_);
    sendButton_=new QPushButton("发送",composerCard); sendButton_->setObjectName("sendButton");
    sendButton_->setCursor(Qt::PointingHandCursor); sendButton_->setFixedHeight(35); sendButton_->setIconSize({17,17});
    composerActions->addWidget(sendButton_);
    composerLayout->addLayout(composerActions); middleLayout->addWidget(composerCard);

    auto *metrics=new QHBoxLayout; metrics->setContentsMargins(7,0,7,0); metrics->setSpacing(10);
    composerHint_=new QLabel(column); composerHint_->setObjectName("composerHint");
    modelCallCount_=new QLabel(column); modelCallCount_->setObjectName("modelCallCount");
    keyStatus_=new QLabel(column); keyStatus_->setObjectName("keyStatus"); keyStatus_->hide();
    usage_=new QLabel(column); usage_->setObjectName("usage");
    metrics->addWidget(composerHint_); metrics->addWidget(modelCallCount_); metrics->addStretch(); metrics->addWidget(usage_);
    auto *manageModels=new QPushButton("管理模型",column); manageModels->setObjectName("manageModels");
    manageModels->setToolTip("打开能力中心的模型连接"); manageModels->setCursor(Qt::PointingHandCursor);
    metrics->addWidget(manageModels); middleLayout->addLayout(metrics);

    split->addWidget(middle); left->setMinimumWidth(228); left->setMaximumWidth(400); middle->setMinimumWidth(546);
    split->setStretchFactor(0,0); split->setStretchFactor(1,1); split->setSizes({264,1056});
    setCentralWidget(root); showReview({}); composer_->setFocus();
    statusBar()->setSizeGripEnabled(false); statusBar()->hide();
    connect(statusBar(),&QStatusBar::messageChanged,this,[this](const QString &message){
        const bool show=!message.isEmpty() && message!="完成" && message!="就绪";
        statusBar()->setVisible(show);
        if (show) QTimer::singleShot(9000,this,[this,message]{
            if (statusBar()->currentMessage()==message) statusBar()->clearMessage();
        });
    });
    connect(composer_,&QPlainTextEdit::textChanged,this,[this]{adjustComposer();});
    connect(qApp,&QApplication::focusChanged,this,[composerCard,this](QWidget *old,QWidget *now) {
        if (old!=composer_ && now!=composer_) return;
        composerCard->setProperty("editing",now==composer_);
        composerCard->style()->unpolish(composerCard); composerCard->style()->polish(composerCard); composerCard->update();
    });
    connect(composer_->document()->documentLayout(),&QAbstractTextDocumentLayout::documentSizeChanged,
            this,[this]{adjustComposer();});
    connect(collapse,&QPushButton::clicked,this,[this]{toggleSidebar(false);});
    connect(expandSidebar_,&QPushButton::clicked,this,[this]{toggleSidebar(true);});
    connect(manageModels,&QPushButton::clicked,this,[this]{openCapabilities(true);});
    connect(modelSettingsButton_,&QPushButton::clicked,this,[this]{openCapabilities(true);});
    connect(search_,&QLineEdit::textChanged,this,[this]{filterNavigation();});
    connect(navigation_,&QTreeWidget::itemCollapsed,this,[this](QTreeWidgetItem *item) {
        if (!item->parent() && search_->text().isEmpty()) collapsedProjects_.insert(item->data(0,Qt::UserRole).toString());
    });
    connect(navigation_,&QTreeWidget::itemExpanded,this,[this](QTreeWidgetItem *item) {
        if (!item->parent() && search_->text().isEmpty()) collapsedProjects_.remove(item->data(0,Qt::UserRole).toString());
    });
    connect(search_,&QLineEdit::returnPressed,this,[this]{
        for (int i=0;i<navigation_->topLevelItemCount();++i) {
            auto *folder=navigation_->topLevelItem(i);
            if (folder->isHidden()) continue;
            for (int j=0;j<folder->childCount();++j) if (!folder->child(j)->isHidden()) {
                navigation_->setCurrentItem(folder->child(j)); composer_->setFocus(); return;
            }
            navigation_->setCurrentItem(folder); composer_->setFocus(); return;
        }
    });
    connect(new QShortcut(QKeySequence("Ctrl+K"),this),&QShortcut::activated,this,[this]{
        toggleSidebar(true); tabs_->setCurrentIndex(0); search_->setFocus(); search_->selectAll();
    });
    connect(new QShortcut(QKeySequence("Ctrl+B"),this),&QShortcut::activated,this,[this]{toggleSidebar(sidebar_->isHidden());});
    connect(new QShortcut(QKeySequence("Ctrl+N"),this),&QShortcut::activated,sessionButton,&QPushButton::click);
    connect(openButton,&QPushButton::clicked,this,[this]{addProject();});
    connect(sessionButton,&QPushButton::clicked,this,[this]{addSession();});
    connect(scheduleButton,&QPushButton::clicked,this,[this]{addSchedule();});
    connect(promptAction, &QAction::triggered, this, [this]() { editPrompts(); });
    connect(themeSystemAction, &QAction::triggered, this, []() { ThemeManager::instance().setMode(ThemeMode::System); });
    connect(themeDarkAction, &QAction::triggered, this, []() { ThemeManager::instance().setMode(ThemeMode::Dark); });
    connect(themeLightAction, &QAction::triggered, this, []() { ThemeManager::instance().setMode(ThemeMode::Light); });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this, updateThemeChecks](bool) { updateThemeChecks(); applyTheme(); });
    connect(workflowButton, &QPushButton::clicked, this, [this]() {
        if (auto *open = findChild<QDialog *>("workflowDesigner",Qt::FindDirectChildrenOnly); open && open->isVisible()) {
            open->raise(); open->activateWindow(); return;
        }
        auto *dialog = new WorkflowDesigner(backend_, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->previewInput(running_ && activeSessionId_==sessionId_ ? QString() : composer_->toPlainText(),false,projectId_);
        connect(dialog, &QDialog::finished, this, [this]{refreshProviders();});
        dialog->show();
    });
    connect(resourcesButton,&QPushButton::clicked,this,[this]{openCapabilities(false);});
    connect(runtimeAction, &QAction::triggered, this, [this]() {
        const QJsonObject runtime = request("runtimeInfo").toObject();
        if (runtime.isEmpty()) return;
        QStringList lines{QStringLiteral("应用目录：") + runtime.value("root").toString(),
                          QStringLiteral("后台任务记录：") + runtime.value("jobs").toString(),
                          QStringLiteral("临时目录：") + runtime.value("tmp").toString(), QString()};
        const QJsonObject tools = runtime.value("tools").toObject();
        for (const QString &name : {QStringLiteral("git"), QStringLiteral("python")}) {
            const QJsonObject tool = tools.value(name).toObject();
            lines << name + QStringLiteral("：")
                + (tool.value("executable").toString().isEmpty() ? QStringLiteral("未找到")
                   : tool.value("executable").toString())
                + QStringLiteral("\n  已安装版本：")
                + ([&]() { QStringList versions; for (const auto &v : tool.value("versions").toArray()) versions << v.toString();
                           return versions.isEmpty() ? QStringLiteral("无") : versions.join(", "); }())
                + QStringLiteral("\n  用户工具目录：") + tool.value("installDirectory").toString();
        }
        showDetails(QStringLiteral("运行目录与基础工具"), lines.join('\n'));
    });
    connect(sendButton_, &QPushButton::clicked, this, [this]() { sendMessage(); });
    connect(attachButton_, &QPushButton::clicked, this, [this]() {
        for (const QString &path : QFileDialog::getOpenFileNames(this, "选择图片、视频或文件")) stageFile(path);
    });
    connect(screenshotButton_, &QPushButton::clicked, this, [this]() {
        showMinimized();
        QTimer::singleShot(400, this, [this]() {
            QScreen *screen = QGuiApplication::primaryScreen();
            QByteArray png; QBuffer buffer(&png);
            const bool captured = screen && buffer.open(QIODevice::WriteOnly)
                && screen->grabWindow(0).save(&buffer, "PNG");
            showNormal(); raise(); activateWindow();
            if (captured) stageImage(png);
            else statusBar()->showMessage("截图失败，请检查桌面截图权限", 8000);
        });
    });
    connect(cancelButton_, &QPushButton::clicked, this, [this]() {
        if (request("interrupt", {{"turnId", activeTurnId_}}).toBool()) statusBar()->showMessage("正在停止当前任务…");
    });
    connect(approveButton_, &QPushButton::clicked, this, [this]() { decide(true); });
    connect(rejectButton_, &QPushButton::clicked, this, [this]() { decide(false); });
    connect(approveTurnButton_, &QPushButton::clicked, this, [this]() {
        if (pending_.isEmpty() || pending_.value("name").toString() == "ask_user"
            || pending_.value("name").toString() == "model_budget"
            || pending_.value("name").toString() == "file_conflict"
            || pending_.value("name").toString() == "command_conflict") return;
        const bool exact = pending_.value("requiresExplicitApproval").toBool();
        if (exact && pending_.value("name").toString() != "run_command"
            && pending_.value("name").toString() != "start_background_job") return;
        if (request("approveTurn", {{"turnId", pending_.value("turnId")}}).toBool()) {
            autoApproveTurn_ = true;
            approvalMode_->setCurrentIndex(1);
            showReview({});
            statusBar()->showMessage(exact
                ? QStringLiteral("本次回答已批准同程序后续命令，参数变化也适用；系统或软件关键文件的破坏性命令仍须三次确认")
                : QStringLiteral("已授权本次回答的后续普通操作；识别出的高风险仍单独确认，普通命令可能有未识别的外部效果"), 8000);
        }
    });
    connect(approveSessionButton_, &QPushButton::clicked, this, [this]() {
        if (pending_.isEmpty() || pending_.value("name").toString() == "ask_user"
            || pending_.value("name").toString() == "model_budget"
            || pending_.value("name").toString() == "file_conflict"
            || pending_.value("name").toString() == "command_conflict") return;
        const bool exact = pending_.value("requiresExplicitApproval").toBool();
        if (exact && pending_.value("name").toString() != "run_command"
            && pending_.value("name").toString() != "start_background_job") return;
        if (request("approveSession", {{"turnId", pending_.value("turnId")}}).toBool()) {
            sessionAutoApprove_ = true;
            sessionFullAutoApprove_ = false;
            approvalDrafts_.insert(sessionId_, 2);
            const QSignalBlocker blocker(approvalMode_);
            approvalMode_->setCurrentIndex(2);
            showReview({});
            statusBar()->showMessage(exact
                ? QStringLiteral("本会话已批准同程序后续命令，参数变化也适用；系统或软件关键文件的破坏性命令仍须三次确认。可在输入框关闭授权")
                : QStringLiteral("已授权本会话后续普通操作；可在输入框关闭。识别出的高风险仍单独确认，普通命令可能有未识别的外部效果"), 10000);
        }
    });
    connect(approveAllSessionButton_, &QPushButton::clicked, this, [this]() {
        if (pending_.isEmpty() || pending_.value("name").toString() == "ask_user"
            || pending_.value("name").toString() == "model_budget"
            || pending_.value("confirmationTotal").toInt() > 0) return;
        if (request("approveSessionAll", {{"turnId", pending_.value("turnId")}}).toBool()) {
            sessionAutoApprove_ = true;
            sessionFullAutoApprove_ = true;
            approvalDrafts_.insert(sessionId_, 3);
            const QSignalBlocker blocker(approvalMode_);
            approvalMode_->setCurrentIndex(3);
            showReview({});
            statusBar()->showMessage(QStringLiteral("本会话后续一般操作免审批；系统或软件关键文件的破坏性操作仍须三次确认。可在输入框切回按风险审批。"), 12000);
        }
    });
    for (const auto &key:{"Ctrl+Return","Ctrl+Enter"}) {
        auto *send=new QShortcut(QKeySequence(key),composer_); send->setContext(Qt::WidgetWithChildrenShortcut);
        connect(send,&QShortcut::activated,this,[this]{if (sendButton_->isEnabled()) sendMessage();});
        auto *answer=new QShortcut(QKeySequence(key),answerBox_); answer->setContext(Qt::WidgetWithChildrenShortcut);
        connect(answer,&QShortcut::activated,this,[this]{if (pending_.value("name")=="ask_user") decide(true);});
    }
    connect(approvalMode_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        const int mode = approvalMode_->currentData().toInt();
        const bool activeTurn = running_ && sessionId_ == activeSessionId_;
        if (activeTurn && mode == 1 && !autoApproveTurn_) {
            const QSignalBlocker blocker(approvalMode_);
            approvalMode_->setCurrentIndex(sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : 0);
            statusBar()->showMessage(QStringLiteral("运行中的本次回答授权可在待审批卡开启；此处可随时开关会话授权。"), 8000);
            return;
        }
        if (!sessionId_.isEmpty()) {
            const bool enabled = mode == 2 || mode == 3;
            const bool full = mode == 3;
            if (sessionAutoApprove_ != enabled || sessionFullAutoApprove_ != full) {
                const QString pendingName = pending_.value("name").toString();
                const bool pendingCanUseFull = activeTurn && full && !pendingName.isEmpty()
                    && pendingName != "ask_user" && pendingName != "model_budget"
                    && pending_.value("confirmationTotal").toInt() == 0;
                const bool pendingCanUseScope = activeTurn && mode == 2 && !pendingName.isEmpty()
                    && pendingName != "ask_user" && pendingName != "model_budget"
                    && pendingName != "file_conflict" && pendingName != "command_conflict"
                    && !pending_.value("requiresExplicitApproval").toBool();
                const bool changed = pendingCanUseFull
                    ? request("approveSessionAll", {{"turnId", pending_.value("turnId")}}).toBool()
                    : pendingCanUseScope
                    ? request("approveSession", {{"turnId", pending_.value("turnId")}}).toBool()
                    : full
                    ? request("setSessionFullAutoApprove", {{"sessionId", sessionId_}, {"enabled", true}}).toBool()
                    : request("setSessionAutoApprove", {{"sessionId", sessionId_}, {"enabled", enabled}}).toBool();
                if (!changed) {
                    const QSignalBlocker blocker(approvalMode_);
                    approvalMode_->setCurrentIndex(sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : autoApproveTurn_ ? 1 : 0);
                    return;
                }
                sessionAutoApprove_ = enabled;
                sessionFullAutoApprove_ = full;
                if (pendingCanUseScope || pendingCanUseFull) showReview({});
                statusBar()->showMessage(full
                    ? QStringLiteral("本会话一般操作免审批；系统或软件关键文件的破坏性操作仍须三次确认，模型提问仍需回答")
                    : enabled
                    ? (pendingCanUseScope
                        ? QStringLiteral("当前操作已批准，本会话自动批准已开启；识别出的高风险仍逐项确认，普通命令也可能有未识别的外部效果")
                        : QStringLiteral("本会话自动批准已开启；当前待确认事项仍需处理，识别出的高风险操作仍逐项确认"))
                    : QStringLiteral("本会话自动批准已关闭"), 8000);
            }
        }
        if (activeTurn && mode == 0 && autoApproveTurn_) {
            const QSignalBlocker blocker(approvalMode_);
            approvalMode_->setCurrentIndex(1);
            statusBar()->showMessage(QStringLiteral("会话授权已关闭；本次回答此前授予的权限仍会在本轮结束后失效。"), 8000);
            return;
        }
        if (!composerSessionKey_.isEmpty()) approvalDrafts_.insert(composerSessionKey_, mode);
    });
    connect(navigation_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item) return;
        projectId_ = item->data(0, Qt::UserRole).toString();
        sessionId_ = item->parent() ? item->data(0, Qt::UserRole + 1).toString() : QString();
        switchComposerDraft();
        setConversationHeading(item);
        refreshFiles(); refreshSchedules(); refreshMessages(); refreshEvents(); refreshPending(); refreshUsage(); refreshJobs(); updateRunControls();
    });
    navigation_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(navigation_, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint &position) { showNavigationMenu(position); });
    connect(chat_, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
        if (url.scheme() == "workbench") {
            const QString id = QUrl::fromPercentEncoding(url.path().mid(1).toUtf8());
            if (url.host() == "turn") {
                if (expandedTurns_.contains(id)) expandedTurns_.remove(id); else expandedTurns_.insert(id);
                preserveScrollOnce_ = true;
                renderChat();
            } else if (url.host()=="copy" && replyTexts_.contains(id)) {
                QGuiApplication::clipboard()->setText(replyTexts_.value(id));
                statusBar()->showMessage("已复制回答",2000);
            } else if (url.host() == "item") showProcessItem(id);
            else if (url.host() == "branch") branchSession(sessionId_, id);
            else if (url.host() == "flow") openWorkflow(id);
            else if (url.host() == "job") toggleJobViewer(id);
        } else if (url.scheme() == "https" || url.scheme() == "http") {
            QDesktopServices::openUrl(url);
        }
    });
    connect(providerCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0) return;
        QSettings().setValue("last_provider_id", providerCombo_->itemData(index).toString());
        refreshKeyStatus();
        renderAttachmentStrip();
    });
    connect(files_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (projectId_.isEmpty()) return;
        const QString path = item->text();
        const QString content = request("readFile", {{"projectId", projectId_}, {"path", path}}).toString();
        showDetails("文件预览 · " + path, content);
    });
    connect(schedules_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (running_) { statusBar()->showMessage("已有任务正在运行"); return; }
        const QString id = request("runSchedule", {{"id", item->data(Qt::UserRole).toString()}, {"force", true}}).toString();
        if (!id.isEmpty()) { sessionId_ = id; activeSessionId_ = id; running_ = true; updateRunControls(); refreshSessions(); refreshMessages(); refreshEvents(); }
    });
    connect(&backend_, &BackendClient::eventReceived, this, [this](const QString &name, const QJsonObject &data) { onEvent(name, data); });
    renderTimer_ = new QTimer(this); renderTimer_->setSingleShot(true); renderTimer_->setInterval(80);
    connect(renderTimer_, &QTimer::timeout, this, [this]() { renderChat(); });
    modelCallTimer_ = new QTimer(this); modelCallTimer_->setInterval(1500);
    connect(modelCallTimer_, &QTimer::timeout, this, [this]() { refreshPending(); });
    applyTheme();
    updateRunControls();
    refresh();
}

void MainWindow::applyTheme() {
    const bool dark = ThemeManager::instance().dark();
    QString css = QStringLiteral(R"(
        QWidget { background:@WINDOW@; color:@TEXT@; font-family:'Microsoft YaHei UI','Noto Sans CJK SC'; font-size:13px; }
        QWidget#sidebar { background:@SIDEBAR@; border-right:1px solid @BORDER@; }
        QWidget#content { background:@WINDOW@; }
        QWidget#composerCard, QWidget#reviewPanel { background:@SURFACE@; border:1px solid @BORDER@; border-radius:12px; }
        QLineEdit,QPlainTextEdit,QComboBox,QListWidget,QTreeWidget { background:@FIELD@; color:@TEXT@; border:1px solid @BORDER@; border-radius:7px; padding:6px; selection-background-color:@SELECTED@; selection-color:#ffffff; }
        QLineEdit:focus,QPlainTextEdit:focus,QComboBox:focus { border-color:@ACCENT@; }
        QLineEdit:disabled,QPlainTextEdit:disabled,QComboBox:disabled { background:@DISABLED_BG@; color:@DISABLED_TEXT@; }
        QComboBox QAbstractItemView { background:@FIELD@; color:@TEXT@; selection-background-color:@SELECTED@; selection-color:#ffffff; }
        QListWidget::item:hover,QTreeWidget::item:hover { background:@HOVER@; color:@TEXT@; }
        QListWidget::item:selected,QTreeWidget::item:selected { background:@SELECTED@; color:#ffffff; }
        QListWidget::item:selected:hover,QTreeWidget::item:selected:hover { background:@SELECTED_HOVER@; color:#ffffff; }
        QTextBrowser#chatView { background:@WINDOW@; color:@TEXT@; border:0; padding:0; font-size:15px; selection-background-color:@SELECTED@; selection-color:#ffffff; }
        QTreeWidget#navigation { background:transparent; border:0; padding:0; }
        QTreeWidget#navigation::item { padding:8px 7px; border-radius:7px; }
        QPushButton,QToolButton { background:@BUTTON@; color:@TEXT@; border:1px solid @BORDER@; border-radius:8px; padding:7px 12px; }
        QPushButton:hover,QToolButton:hover { background:@HOVER@; color:@TEXT@; }
        QPushButton:pressed,QToolButton:pressed { background:@PRESSED@; color:@TEXT@; }
        QPushButton:disabled,QToolButton:disabled { color:@DISABLED_TEXT@; background:@DISABLED_BG@; border-color:@BORDER@; }
        QPushButton#primaryButton,QPushButton#sendButton,QPushButton[primary="true"] { background:@PRIMARY@; color:@PRIMARY_TEXT@; border:0; font-weight:bold; }
        QPushButton#primaryButton:hover,QPushButton#sendButton:hover,QPushButton[primary="true"]:hover { background:@PRIMARY_HOVER@; color:@PRIMARY_TEXT@; }
        QPushButton#primaryButton:disabled,QPushButton#sendButton:disabled,QPushButton[primary="true"]:disabled { background:@DISABLED_BG@; color:@DISABLED_TEXT@; }
        QTabWidget::pane { border:0; }
        QTabBar::tab { background:transparent; color:@MUTED@; padding:9px 15px; border-bottom:2px solid transparent; }
        QTabBar::tab:hover { background:@HOVER@; color:@TEXT@; }
        QTabBar::tab:selected { color:@TEXT@; border-bottom:2px solid @ACCENT@; }
        QStatusBar { background:@SIDEBAR@; border-top:1px solid @BORDER@; color:@MUTED@; }
        QMenu { background:@SURFACE@; color:@TEXT@; border:1px solid @BORDER@; }
        QMenu::item { padding:8px 22px; color:@TEXT@; }
        QMenu::item:selected { background:@SELECTED@; color:#ffffff; }
        QMenu#navigationMenu { padding:6px 9px; }
        QMenu#navigationMenu::item { padding:8px 16px 8px 10px; border-radius:5px; }
        QMenu#navigationMenu::separator { height:1px; background:@LINE@; margin:5px 8px; }
        QToolTip { background:@SURFACE@; color:@TEXT@; border:1px solid @BORDER@; padding:5px; }
        QLabel#projectLabel,QLabel#keyStatus,QLabel#usage,QLabel#taskCount,QLabel#composerHint { color:@MUTED@; }
        QLabel#approvalScopeHint,QLabel#queuedStatus,QLabel#attachmentWarning { color:@NOTICE@; }
        QLabel,QTabBar,QTabWidget,QWidget#sidebarTabs::pane {background:transparent;}
        QFrame#rule, QSplitter::handle { background:@LINE@; border:0; }
        QLabel#brandTitle {font-size:16px;font-weight:700;}
        QLabel#conversationTitle {font-size:15px;font-weight:650;}
        QLabel#projectCrumb {font-size:14px;color:@MUTED@;}
        QLabel#welcomeTitle {font-size:26px;font-weight:700;}
        QLabel#welcomeText {font-size:14px;color:@MUTED@;}
        QLabel#modelCallCount,QLabel#usage,QLabel#composerHint {font-size:12px;color:@MUTED@;}
        QLabel#taskCount {padding:6px 9px;color:@ACCENT@;}
        QLabel#newHint {color:@MUTED@;font-size:11px;}
        QPushButton[subtle="true"],QToolButton[subtle="true"] {background:transparent;border:1px solid transparent;border-radius:8px;padding:6px 7px;font-size:13px;}
        QPushButton[subtle="true"]:hover,QToolButton[subtle="true"]:hover {background:@HOVER@;color:@TEXT@;}
        QPushButton[subtle="true"]:focus,QToolButton[subtle="true"]:focus {border:1px solid @ACCENT@;}
        QPushButton[subtle="true"]:disabled,QToolButton[subtle="true"]:disabled {background:transparent;color:@DISABLED_TEXT@;}
        QToolButton#settingsButton::menu-indicator {image:none;width:0;}
        QPushButton#newChat {text-align:left;font-weight:600;font-size:14px;border:1px solid @LINE@;background:@SURFACE@;padding:0 11px;border-radius:10px;}
        QPushButton#newChat:hover {background:@HOVER@;}
        QLineEdit#sessionSearch {background:transparent;border:1px solid transparent;padding:0 5px;border-radius:9px;}
        QLineEdit#sessionSearch:hover {background:@HOVER@;}
        QLineEdit#sessionSearch:focus {background:@FIELD@;border:1px solid @ACCENT@;}
        QTabWidget#sidebarTabs::pane,QTabWidget#sidebarTabs QStackedWidget {background:transparent;border:0;}
        QTabWidget#sidebarTabs QTabBar::tab {padding:7px 10px;font-size:13px;}
        QTabWidget#sidebarTabs QTabBar::tab:selected {font-weight:600;}
        QTreeWidget#navigation,QListWidget#projectFiles,QListWidget#schedules {background:@SIDEBAR@;padding:6px 0;border:0;outline:0;}
        QTableWidget#resourceModelsTable {border:1px solid @LINE@;border-radius:9px;gridline-color:@LINE@;selection-background-color:@SELECTED@;selection-color:#ffffff;outline:none;}
        QTableWidget#resourceModelsTable::item {padding:4px 9px;border-bottom:1px solid @LINE@;}
        QTableWidget#resourceModelsTable QHeaderView::section {background:@SIDEBAR@;color:@MUTED@;border:none;padding:9px;text-align:left;}
        QListWidget#projectFiles::item,QListWidget#schedules::item {padding:7px 4px;}
        QPushButton[example="true"] {background:@SURFACE@;color:@TEXT@;border:1px solid @LINE@;border-radius:12px;padding:10px 15px;font-size:14px;}
        QPushButton[example="true"]:hover {background:@HOVER@;border-color:@ACCENT@;}
        QWidget#composerCard {background:@COMPOSER@; border-radius:19px; border:1px solid @BORDER@;}
        QWidget#composerCard[editing="true"] {border:1px solid @ACCENT@;}
        QWidget#reviewPanel {background:@COMPOSER@;border-radius:14px;border:1px solid @BORDER@;}
        QWidget#reviewPanel QPushButton {padding:7px 5px;}
        QScrollArea#attachmentScroll,QScrollArea#attachmentScroll QWidget,QWidget#attachmentStrip {background:transparent;border:0;}
        QPushButton#attachmentChip {padding:5px 9px;border:1px solid @BORDER@;border-radius:11px;background:@SURFACE@;}
        QPushButton#attachmentChip:hover {background:@HOVER@;border-color:@ACCENT@;}
        QPushButton#sendButton,QPushButton#setupButton {border-radius:15px;padding:7px 14px;background:@SEND@;color:@SENDTEXT@;border:none;font-size:14px;font-weight:600;}
        QPushButton#sendButton:hover,QPushButton#setupButton:hover {background:@SENDHOVER@;}
        QPushButton#sendButton:disabled {background:@DISABLED_BG@;color:@DISABLED_TEXT@;}
        QPushButton#manageModels {color:@MUTED@;font-size:12px;padding:3px;background:transparent;border:none;}
        QPushButton#manageModels:hover {color:@ACCENT@;}
        QPushButton#jumpToLatest {border:1px solid @BORDER@;background:@SURFACE@;border-radius:17px;padding:0;}
        QPushButton#jumpToLatest:hover {background:@HOVER@;}
        QScrollBar:vertical {background:transparent;width:10px;margin:2px;}
        QScrollBar::handle:vertical {background:@SCROLL@;border-radius:3px;min-height:26px;}
        QScrollBar::handle:vertical:hover {background:@MUTED@;}
        QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical {background:transparent;}
        QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0;}
        QStatusBar {padding:2px 8px;font-size:12px;}
    )");
    const struct { const char *token; const char *darkValue; const char *lightValue; } colors[] = {
        {"@WINDOW@", "#19191d", "#ffffff"}, {"@SIDEBAR@", "#202025", "#f7f7fa"},
        {"@COMPOSER@", "#26262c", "#fdfdff"}, {"@LINE@", "#313138", "#e8e8ef"},
        {"@SEND@", "#eaeafd", "#302c4b"}, {"@SENDTEXT@", "#28243c", "#ffffff"},
        {"@SENDHOVER@", "#ffffff", "#5044a0"}, {"@SCROLL@", "#46464f", "#c9cad4"},
        {"@SURFACE@", "#252529", "#ffffff"}, {"@FIELD@", "#242428", "#ffffff"},
        {"@TEXT@", "#eef0f3", "#20242b"}, {"@MUTED@", "#b5bbc5", "#526070"},
        {"@BORDER@", "#44444e", "#d6d6e1"}, {"@BUTTON@", "#303039", "#f4f4f7"},
        {"@HOVER@", "#36363f", "#ededf5"}, {"@PRESSED@", "#414151", "#dfdfec"},
        {"@SELECTED@", "#4168aa", "#315b9d"}, {"@SELECTED_HOVER@", "#31568f", "#244c86"},
        {"@ACCENT@", "#b6b5ff", "#594dc1"}, {"@PRIMARY@", "#dbdafe", "#584ab8"},
        {"@PRIMARY_TEXT@", "#18181b", "#ffffff"}, {"@PRIMARY_HOVER@", "#ffffff", "#244c86"},
        {"@DISABLED_BG@", "#292b30", "#e8ebef"}, {"@DISABLED_TEXT@", "#aeb3bd", "#65707f"},
        {"@NOTICE@", "#dcc38d", "#765010"}
    };
    for (const auto &color : colors)
        css.replace(QLatin1StringView(color.token), QLatin1StringView(dark ? color.darkValue : color.lightValue));
    setStyleSheet(css);
    setWindowIcon(WorkbenchIcons::icon("brand",chat::ink()));
    for (auto *b:findChildren<QAbstractButton *>()) {
        const auto glyph=b->property("glyph").toString();
        if (!glyph.isEmpty()) b->setIcon(WorkbenchIcons::icon(glyph,b->property("example").toBool()?chat::accent():chat::ink()));
    }
    if (auto *a=search_->findChild<QAction *>("searchGlyph")) a->setIcon(WorkbenchIcons::icon("search",chat::muted()));
    sendButton_->setIcon(WorkbenchIcons::icon("send",dark?"#28243c":"#ffffff"));
    if (chat_) renderChat();
}

QJsonValue MainWindow::request(const QString &method, const QJsonObject &params) {
    const auto response = backend_.call(method, params);
    if (!response.value("ok").toBool()) { statusBar()->showMessage("错误：" + response.value("error").toString(), 10000); return {}; }
    return response.value("result");
}
void MainWindow::refresh() { refreshProjects(); refreshProviders(); refreshFiles(); refreshSchedules(); refreshMessages(); refreshEvents(); refreshPending(); refreshUsage(); refreshJobs(); }
void MainWindow::refreshProjects() {
    const auto previousScroll=navigation_->verticalScrollBar()->value();
    const QString previousProject = projectId_;
    const QString previousSession = sessionId_;
    activeTasks_.clear();
    int pendingCount = 0;
    for (const QJsonValue &value : request("activeTasks").toArray()) {
        const QJsonObject task = value.toObject();
        const QString id = task.value("sessionId").toString();
        if (id.isEmpty()) continue;
        activeTasks_.insert(id, task);
        if (!task.value("pendingName").toString().isEmpty()
            || !task.value("pending").toObject().value("name").toString().isEmpty()) ++pendingCount;
    }
    taskCount_->setText(QStringLiteral("运行中 %1%2").arg(activeTasks_.size()).arg(
        pendingCount ? QStringLiteral(" · 待确认 %1").arg(pendingCount) : QString()));
    taskCount_->setVisible(!activeTasks_.isEmpty());
    const QSignalBlocker blocker(navigation_);
    navigation_->clear();
    QTreeWidgetItem *selected = nullptr;
    for (const auto &value : request("projects").toArray()) {
        const auto project = value.toObject();
        const QString projectId = project.value("id").toString();
        const QString projectName = project.value("name").toString();
        int projectRunning = 0;
        for (const QJsonObject &task : activeTasks_)
            if (task.value("projectId").toString() == projectId) ++projectRunning;
        auto *group = new QTreeWidgetItem(navigation_, {projectName
            + (projectRunning ? QStringLiteral("  · %1").arg(projectRunning) : QString())});
        group->setData(0, Qt::UserRole, projectId);
        group->setData(0, Qt::UserRole + 2, projectName);
        const QString path = project.value("path").toString();
        group->setData(0, projectPathRole, path);
        group->setToolTip(0, QDir::toNativeSeparators(path)
                            + (projectRunning ? QStringLiteral("\n运行中 %1 个任务").arg(projectRunning) : QString()));
        group->setExpanded(true);
        if (!selected && (projectId == previousProject || previousProject.isEmpty())) selected = group;
        for (const auto &sessionValue : request("sessions", {{"projectId", projectId}}).toArray()) {
            const auto session = sessionValue.toObject();
            const QString sessionId = session.value("id").toString();
            const QString title = session.value("title").toString("新对话");
            const QJsonObject task = activeTasks_.value(sessionId);
            const QString pendingName = task.value("pendingName").toString(
                task.value("pending").toObject().value("name").toString());
            auto *conversation = new QTreeWidgetItem(group,{title});
            conversation->setData(0,Qt::UserRole+3,task.isEmpty()?0:pendingName.isEmpty()?1:2);
            conversation->setData(0, Qt::UserRole, projectId);
            conversation->setData(0, Qt::UserRole + 1, sessionId);
            conversation->setData(0, Qt::UserRole + 2, title);
            conversation->setToolTip(0, title + (task.isEmpty() ? QString()
                : pendingName.isEmpty() ? QStringLiteral("\n任务运行中")
                : QStringLiteral("\n等待确认：") + pendingName));
            if (projectId == previousProject && sessionId == previousSession) selected = conversation;
        }
    }
    if (!selected && navigation_->topLevelItemCount() > 0) selected = navigation_->topLevelItem(0);
    if (selected && previousProject.isEmpty() && selected->childCount() > 0) selected = selected->child(0);
    navigation_->setCurrentItem(selected);
    filterNavigation();
    if (!previousProject.isEmpty()) navigation_->verticalScrollBar()->setValue(previousScroll);
    projectId_ = selected ? selected->data(0, Qt::UserRole).toString() : QString();
    sessionId_ = selected && selected->parent() ? selected->data(0, Qt::UserRole + 1).toString() : QString();
    switchComposerDraft();
    setConversationHeading(selected);
}

void MainWindow::openCapabilities(bool models) {
    auto *dialog=dynamic_cast<CapabilityDialog *>(findChild<QDialog *>("capabilityDialog",Qt::FindDirectChildrenOnly));
    if (!dialog || !dialog->isVisible()) {
        dialog=new CapabilityDialog(backend_,this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog,&QDialog::finished,this,[this,dialog]{
            const auto target=dialog->selectedProviderId();
            refreshProviders();
            const int index=providerCombo_->findData(target);
            if (!target.isEmpty() && index>=0) {
                providerCombo_->setCurrentIndex(index);
                QSettings().setValue("last_provider_id",target);
                composer_->setFocus();
            }
            updateRunControls(); updateWelcome();
        });
        dialog->show();
    }
    if (models) dialog->focusModels(providerCombo_->currentData().toString());
    dialog->raise(); dialog->activateWindow();
}

void MainWindow::filterNavigation() {
    const auto filter=search_->text().trimmed();
    const auto pathFilter=QDir::fromNativeSeparators(filter);
    if (!filter.isEmpty()) tabs_->setCurrentIndex(0);
    const QSignalBlocker blocker(navigation_);
    for (int i=0;i<navigation_->topLevelItemCount();++i) {
        auto *g=navigation_->topLevelItem(i);
        const auto name=g->data(0,Qt::UserRole+2).toString();
        const bool match=filter.isEmpty() || name.contains(filter,Qt::CaseInsensitive)
            || g->data(0,projectPathRole).toString().contains(pathFilter,Qt::CaseInsensitive);
        bool any=match;
        for (int j=0;j<g->childCount();++j) {
            auto *c=g->child(j);
            const bool show=match || c->data(0,Qt::UserRole+2).toString().contains(filter,Qt::CaseInsensitive);
            c->setHidden(!show); any|=show;
        }
        g->setHidden(!any);
        g->setExpanded(!filter.isEmpty() || !collapsedProjects_.contains(g->data(0,Qt::UserRole).toString()));
    }
}
void MainWindow::toggleSidebar(bool visible) {
    sidebar_->setVisible(visible);
    expandSidebar_->setVisible(!visible);
}
void MainWindow::setConversationHeading(QTreeWidgetItem *item) {
    const auto *group=item && item->parent() ? item->parent() : item;
    currentProjectName_=group ? group->data(0,Qt::UserRole+2).toString() : QString();
    const auto title=item && item->parent() ? item->data(0,Qt::UserRole+2).toString() : QStringLiteral("新对话");
    conversationTitle_->setText(title); conversationTitle_->setToolTip(title.toHtmlEscaped());
    projectCrumb_->setVisible(group!=nullptr && width()>=970);
    projectCrumb_->setText(projectCrumb_->fontMetrics().elidedText(currentProjectName_,Qt::ElideMiddle,132)+"    / ");
    projectCrumb_->setToolTip(group ? group->toolTip(0) : "");
}
void MainWindow::adjustComposer() {
    if (!composer_) return;
    if (review_ && !pending_.isEmpty()) {
        const auto name=pending_.value("name").toString();
        const bool brief=name=="ask_user" || name=="model_budget";
        const bool compact=height()<700 || !stagedAttachments_.isEmpty();
        const int detailsHeight=brief ? 76 : (compact ? 108 : 172);
        if (review_->minimumHeight()!=detailsHeight) review_->setFixedHeight(detailsHeight);
    }
    const int lines=qMax(1,composer_->document()->lineCount());
    const int limit=height()<690 || (reviewPanel_ && reviewPanel_->isVisible()) ? 82 : 174;
    const int desired=qBound(55,lines*composer_->fontMetrics().lineSpacing()+20,limit);
    if (desired!=composer_->height()) composer_->setFixedHeight(desired);
}
void MainWindow::resizeEvent(QResizeEvent *event) {
    QMainWindow::resizeEvent(event);
    if (!composer_) return;
    projectCrumb_->setVisible(!currentProjectName_.isEmpty() && width()>=970);
    adjustComposer();
}
void MainWindow::updateWelcome() {
    if (!pages_ || !providerCombo_) return;
    const bool empty=messages_.isEmpty() && !(running_ && sessionId_==activeSessionId_);
    pages_->setCurrentWidget(empty ? welcome_ : chat_);
    const bool needsModel=providerCombo_->currentIndex()<0;
    const bool needsProject=projectId_.isEmpty();
    setupButton_->setVisible(needsModel || needsProject);
    suggestions_->setVisible(!needsModel && !needsProject);
    welcomeTitle_->setText("今天想完成什么？");
    setupButton_->setText(needsModel ? "连接模型" : "打开项目");
    welcomeText_->setText(needsModel ? "先在能力中心连接模型，支持智增增、其他聚合平台、厂商 API 和 Ollama。"
        : needsProject ? "选择一个工作目录，开始编程、管理文件或检索资料。"
        : "在 "+oneLine(currentProjectName_,32)+" 中开始一段新对话");
}

void MainWindow::refreshProviders() {
    QString selected=providerCombo_->currentData().toString();
    if (selected.isEmpty()) selected=QSettings().value("last_provider_id").toString();
    const QSignalBlocker blocker(providerCombo_);
    providerCombo_->clear(); providerProfiles_.clear();
    for (const auto &v:request("providers").toArray()) {
        const auto p=v.toObject();
        const auto model=p.value("model").toString();
        const auto id=p.value("id").toString();
        providerProfiles_.insert(id,p);
        if (!p.value("enabled").toBool(true) || model.trimmed().isEmpty()) continue;
        const auto name=p.value("name").toString().trimmed();
        const auto modes=p.value("modalities").toArray();
        const auto capability=modes.contains("video") ? "视频" : modes.contains("image") ? "图文" : "文本";
        const auto label=name.isEmpty() || name.contains(model,Qt::CaseInsensitive) ? (name.isEmpty()?model:name)
                          : name+" · "+model;
        providerCombo_->addItem(label+" · "+capability,id);
        providerCombo_->setItemData(providerCombo_->count()-1,label+" · "+capability,Qt::ToolTipRole);
    }
    int index=providerCombo_->findData(selected);
    if (index<0 && providerCombo_->count()>0) index=0;
    providerCombo_->setCurrentIndex(index);
    providerCombo_->setVisible(index>=0);
    modelSettingsButton_->setVisible(index<0);
    refreshKeyStatus(); renderAttachmentStrip(); updateWelcome();
}
void MainWindow::refreshKeyStatus() {
    const auto id=providerCombo_->currentData().toString();
    const auto source=id.isEmpty() ? QString() : request("keySource",{{"providerId",id}}).toString();
    const QString label=source=="saved" ? "已存系统凭据库" : source=="session" ? "本次运行有效"
                        : source=="environment" ? "环境变量" : source=="local" ? "本地连接" : "未设置";
    keyStatus_->setText("密钥："+label);
    providerCombo_->setToolTip(providerCombo_->currentText().toHtmlEscaped()+"\n"+keyStatus_->text()
                               +"\n切换后用于下一轮。配置连接请打开能力中心。");
    if (auto *manage=findChild<QPushButton *>("manageModels")) {
        manage->setText("管理模型");
        manage->setToolTip(id.isEmpty()?"打开能力中心的模型连接":keyStatus_->text()+"\n打开能力中心的模型连接");
    }
}
void MainWindow::refreshSessions() {
    refreshProjects();
}
void MainWindow::refreshFiles() {
    files_->clear(); if (projectId_.isEmpty()) return;
    const auto paths = request("listFiles", {{"projectId", projectId_}}).toString().split('\n');
    for (const auto &path : paths) if (!path.isEmpty()) files_->addItem(path);
}
void MainWindow::refreshSchedules() {
    schedules_->clear(); if (projectId_.isEmpty()) return;
    for (const auto &v : request("schedules", {{"projectId", projectId_}}).toArray()) {
        const auto s = v.toObject();
        auto *item = new QListWidgetItem((s.value("enabled").toBool() ? "◷ " : "⏸ ") + s.value("name").toString() + "\n下次 " + s.value("nextAt").toString(), schedules_);
        item->setData(Qt::UserRole, s.value("id").toString());
        item->setToolTip("双击立即运行；关闭桌面版后的自动触发请按 README 配置系统计划任务。");
    }
}
void MainWindow::refreshMessages() {
    messages_ = sessionId_.isEmpty() ? QJsonArray{} : request("messages", {{"sessionId", sessionId_}}).toArray();
    renderChat();
}
void MainWindow::renderChat() {
    if (!chat_ || !pages_) return;
    const bool preserve=preserveScrollOnce_;
    preserveScrollOnce_=false;
    updateWelcome();
    QVector<ChatRow> rows;
    replyTexts_.clear();
    const auto action=[](const QString &verb,const QString &id) {
        return "workbench://"+verb+"/"+QString::fromLatin1(QUrl::toPercentEncoding(id));
    };
    const auto pushUser=[&rows](const QJsonObject &message) {
        QStringList names;
        for (const auto &a:message.value("meta").toObject().value("attachments").toArray())
            names << a.toObject().value("name").toString();
        QString text=message.value("content").toString();
        if (!names.isEmpty()) text=names.join("   ·   ")+"\n"+text;
        if (!text.trimmed().isEmpty()) rows.append({ChatRow::User,text,{}});
    };
    struct MessageTurn {
        QJsonObject user;
        QVector<QJsonObject> steers, assistants, tools, notices;
    };
    QVector<MessageTurn> messages;
    for (const auto &value:messages_) {
        const auto m=value.toObject();
        const auto role=m.value("role").toString();
        if (role=="user" && (!m.value("meta").toObject().value("steer").toBool() || messages.isEmpty())) {
            messages.append(MessageTurn{m}); continue;
        }
        if (messages.isEmpty()) messages.append(MessageTurn{});
        auto &turn=messages.last();
        if (role=="user") turn.steers.append(m);
        else if (role=="assistant") turn.assistants.append(m);
        else if (role=="tool") turn.tools.append(m);
        else if (role=="notice") turn.notices.append(m);
    }
    QVector<int> records(messages.size(),-1);
    int candidate=int(messages.size())-1;
    for (int i=int(turns_.size())-1;i>=0 && candidate>=0;--i) {
        const auto &prompt=turns_.at(i).prompt;
        int match=candidate;
        while (!prompt.isEmpty() && match>=0 && messages[match].user.value("content").toString()!=prompt) --match;
        if (match>=0) { records[match]=i; candidate=match-1; }
    }
    for (int i=0;i<messages.size();++i) {
        const auto &turn=messages.at(i);
        const auto *events=records[i]<0 ? nullptr : &turns_.at(records[i]);
        const auto turnId=events ? events->id : "archive-"+QString::number(turn.user.value("id").toInteger())+"-"+QString::number(i);
        const bool active=events && running_ && sessionId_==activeSessionId_ && events->id==activeTurnId_;
        const bool expanded=expandedTurns_.contains(turnId);
        pushUser(turn.user);
        for (const auto &steer:turn.steers) pushUser(steer);

        QVector<ChatRow> details;
        QString latest,partial,finalText,answerId;
        int read=0,commands=0,other=0,issues=0;
        QMap<QString,QString> changes;
        if (events) {
            for (const auto &decision:events->decisions)
                details.append({ChatRow::Note,"分支  ·  "+oneLine(decision,300),{}});
            for (const auto &id:events->itemIds) {
                const auto item=activityDetails_.value(id);
                const auto data=item.value("data").toObject();
                const auto type=item.value("type").toString(), status=data.value("status").toString();
                const auto name=data.value("name").toString();
                const auto agent=data.value("agentName").toString();
                if (type=="assistant") {
                    const auto kind=data.value("nodeType").toString();
                    if (active && status.isEmpty()) {
                        if (kind=="condition") latest="正在选择分支";
                        else if (kind=="loop") latest="正在检查循环条件";
                        else {
                            partial=activityTexts_.value(id);
                            latest=partial.isEmpty() ? "正在思考" : "正在回复";
                        }
                        if (!agent.isEmpty()) latest=oneLine(agent,22)+" · "+latest;
                    }
                    // Assistant text belongs to the reply or the handoff, never count
                    // the same model tool request again as a second operation.
                    continue;
                }
                if (type!="tool" && type!="fileChange" && type!="question") continue;
                const bool edit=type=="fileChange" || name=="write_file" || name=="apply_patch";
                const bool success=status=="completed" || status=="完成";
                const bool issue=!success && !status.isEmpty();
                const auto path=data.value("path").toString(data.value("arguments").toObject().value("path").toString());
                if (issue) ++issues;
                if (name=="list_files" || name=="read_file" || name=="search_code" || data.value("sourceKind")=="web_search") ++read;
                else if (name=="run_command" || name=="start_background_job") ++commands;
                else if (edit && success && !data.value("unchanged").toBool() && !path.isEmpty()) changes.insert(path,id);
                else ++other;
                const QString result=data.value("unchanged").toBool() ? "未变化" : success ? "完成"
                    : status=="declined" ? "拒绝" : status=="interrupted" || status=="cancelled" ? "中断"
                    : issue ? "失败" : active ? "进行中" : "未完成";
                const auto caption=oneLine(toolLabel(data),105);
                if (active && status.isEmpty()) latest=oneLine(caption,50);
                details.append({ChatRow::Step,{},{{caption+"   ·   "+result,action("item",id),
                    issue ? "warning" : name=="run_command" ? "terminal" : edit ? "files"
                      : name.startsWith("source_") ? "globe" : "search"}}});
            }
        }
        if (!events || events->itemIds.isEmpty()) {
            for (const auto &tool:turn.tools) {
                ++other;
                details.append({ChatRow::Note,tool.value("meta").toObject().value("name").toString("工具")
                        +"  ·  "+oneLine(safeOutput(tool.value("content").toString()),220),{}});
            }
        }
        for (const auto &m:turn.assistants) {
            const auto meta=m.value("meta").toObject();
            const auto content=m.value("content").toString();
            if (content.trimmed().isEmpty()) continue;
            if (meta.value("workflow_internal").toBool() || !meta.value("tool_calls").toArray().isEmpty()) {
                const auto author=meta.value("agent_name").toString("助手");
                details.append({ChatRow::Note,author+"  ·  "+oneLine(content,380),{}});
                continue;
            }
            if (!finalText.isEmpty()) details.append({ChatRow::Note,oneLine(finalText,380),{}});
            finalText=content; answerId=m.value("id").toVariant().toString();
        }

        if (active || !details.isEmpty()) {
            QStringList summary;
            if (active) {
                const auto pendingName=pending_.value("name").toString();
                if (!pendingName.isEmpty()) latest=pendingName=="ask_user" ? "等待你的回答" : "等待你确认";
                summary << (latest.isEmpty() ? "正在处理" : latest);
            } else {
                int duration=events ? int(QDateTime::fromString(events->startedAt,Qt::ISODateWithMs)
                         .secsTo(QDateTime::fromString(events->finishedAt,Qt::ISODateWithMs))) : 0;
                if (duration>0) summary << (duration<60 ? QString("用时 %1 秒").arg(duration)
                                        : QString("用时 %1 分 %2 秒").arg(duration/60).arg(duration%60));
                else summary << (expanded ? "收起过程" : "查看过程");
            }
            if (read) summary << QString("检索 %1 次").arg(read);
            if (commands) summary << QString("命令 %1 条").arg(commands);
            if (other && !active) summary << QString("操作 %1 次").arg(other);
            if (issues) summary << QString("%1 项未成功").arg(issues);
            QList<ChatLink> labels;
            if (details.isEmpty()) labels.append({summary.join("   ·   "),{},"sparkle"});
            else labels.append({summary.join("   ·   "),action("turn",turnId),expanded ? "down" : "right"});
            if (active && events) labels.append({"工作流",action("flow",turnId),"workflow"});
            rows.append({active ? ChatRow::Running : ChatRow::Summary,{},labels});
            if (expanded) rows+=details;
        }
        if (!finalText.isEmpty()) rows.append({ChatRow::Answer,finalText,{}});
        else if (active && !partial.isEmpty()) rows.append({ChatRow::Answer,partial,{}});
        QString reason;
        if (events && !active && (events->status=="failed" || events->status=="interrupted")) {
            reason=events->reason.trimmed();
            const auto title=events->status=="failed" ? "任务失败" : "任务已停止";
            rows.append({ChatRow::Problem,title+(reason.isEmpty()?QString():"  ·  "+reason),{}});
        }
        QSet<QString> notices;
        for (const auto &notice:turn.notices) {
            const auto msg=notice.value("content").toString().trimmed();
            if (msg.isEmpty() || notices.contains(msg) || msg==reason || msg==finalText) continue;
            notices.insert(msg);
            rows.append({ChatRow::Problem,msg,{}});
        }
        if (!changes.isEmpty()) {
            const auto key="changes-"+turnId;
            const bool open=expandedTurns_.contains(key);
            rows.append({ChatRow::Changes,{},{{QString("已修改 %1 个文件").arg(changes.size()),action("turn",key),open?"down":"right"}}});
            if (open) for (auto it=changes.cbegin();it!=changes.cend();++it)
                rows.append({ChatRow::Step,{},{{it.key(),action("item",it.value()),"files"}}});
        }
        if (events) for (const auto &entry:jobs_) {
            const auto job=entry.toObject();
            if (job.value("turnId").toString()!=turnId) continue;
            const auto id=job.value("jobId").toString(), state=job.value("status").toString();
            if (id.isEmpty()) continue;
            const auto stateText=state=="running" || state=="starting" ? "运行中" : state=="completed" ? "已完成"
                : state=="cancelled" ? "已取消" : state=="timed_out" ? "已超时" : state=="interrupted" ? "已中断" : "失败";
            const QString percent=job.value("percent").isDouble() ? QString(" %1%").arg(qRound(job.value("percent").toDouble())) : QString();
            const auto *viewer=jobViewers_.value(id,nullptr);
            const bool visible=viewer && viewer->state()!=QProcess::NotRunning;
            rows.append({ChatRow::Job,oneLine(job.value("title").toString(),65)+"  ·  "+stateText+percent,
                         {{visible ? "隐藏进度" : "显示进度",action("job",id),"clock"}}});
        }
        if (!active) {
            QList<ChatLink> links;
            if (!finalText.isEmpty() && !answerId.isEmpty() && answerId!="0") {
                replyTexts_.insert(answerId,finalText);
                links.append({"复制",action("copy",answerId),"copy"});
                links.append({"分支到新聊天",action("branch",answerId),"branch"});
            }
            if (events) links.append({"工作流",action("flow",turnId),"workflow"});
            if (!links.isEmpty()) rows.append({ChatRow::Actions,{},links});
        }
    }
    chat_->present(composerSessionKey_,std::move(rows),preserve);
}
void MainWindow::refreshEvents() {
    turns_.clear(); turnIndices_.clear(); activityTexts_.clear(); activityDetails_.clear();
    if (sessionId_.isEmpty()) return;
    for (const auto &value : request("turns", {{"sessionId", sessionId_}}).toArray()) {
        const QJsonObject record = value.toObject();
        const QString id = record.value("id").toString();
        if (id.isEmpty()) continue;
        turnIndices_.insert(id, turns_.size());
        turns_.push_back({id, record.value("prompt").toString(), record.value("status").toString(),
                          record.value("reason").toString(), {}, {}, {},
                          record.value("startedAt").toString(),record.value("finishedAt").toString()});
    }
    QVector<QJsonObject> events;
    qint64 afterId = 0;
    constexpr int pageSize = 100;
    for (int pageNumber = 0; pageNumber < 500; ++pageNumber) {
        const auto page = request("events", {{"sessionId", sessionId_}, {"afterId", static_cast<double>(afterId)}, {"limit", pageSize}}).toArray();
        if (page.isEmpty()) break;
        for (const auto &value : page) events.push_back(value.toObject());
        if (events.size() > 5000) events.erase(events.begin(), events.begin() + (events.size() - 5000));
        const qint64 nextId = page.last().toObject().value("id").toInteger();
        if (nextId <= afterId || page.size() < pageSize) break;
        afterId = nextId;
    }
    replayingEvents_ = true;
    for (const auto &event : events) {
        QJsonObject payload = event.value("data").toObject();
        payload.insert("sessionId", event.value("sessionId"));
        payload.insert("turnId", event.value("turnId"));
        const QString storedType = event.value("type").toString();
        const QString eventName = storedType == "turn.started" ? "turnStarted"
                                : storedType == "turn.completed" ? "turnCompleted"
                                : storedType == "workflow.route" ? "workflowRoute"
                                : storedType == "item.started" ? "itemStarted"
                                : storedType == "item.delta" ? "itemDelta"
                                : storedType == "item.completed" ? "itemCompleted" : storedType;
        if (eventName == "itemStarted" || eventName == "itemCompleted") {
            QJsonObject detail = payload;
            detail.remove("itemId"); detail.remove("type");
            payload.insert("data", detail);
        }
        handleTaskEvent(eventName, payload);
    }
    replayingEvents_ = false;
    renderChat();
}
void MainWindow::refreshPending() {
    const QJsonObject state = sessionId_.isEmpty()
        ? QJsonObject{} : request("active", {{"sessionId", sessionId_}}).toObject();
    running_ = state.value("busy").toBool();
    activeSessionId_ = state.value("sessionId").toString();
    activeTurnId_ = state.value("turnId").toString();
    autoApproveTurn_ = state.value("autoApproveTurn").toBool();
    sessionAutoApprove_ = state.contains("sessionAutoApprove")
        ? state.value("sessionAutoApprove").toBool()
        : (!sessionId_.isEmpty() && request("sessionAutoApprove", {{"sessionId", sessionId_}}).toBool());
    sessionFullAutoApprove_ = state.contains("sessionFullAutoApprove")
        ? state.value("sessionFullAutoApprove").toBool()
        : (!sessionId_.isEmpty() && request("sessionFullAutoApprove", {{"sessionId", sessionId_}}).toBool());
    updateModelCallCount(state);
    if (running_ && activeSessionId_ == sessionId_) {
        const QSignalBlocker blocker(approvalMode_);
        approvalMode_->setCurrentIndex(sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : autoApproveTurn_ ? 1 : 0);
    }
    QJsonObject pending = state.value("pending").toObject();
    if (!pending.isEmpty()) pending.insert("turnId", activeTurnId_);
    if (pending.value("name").toString().isEmpty() || activeSessionId_ != sessionId_) pending = {};
    if (pending != pending_) showReview(pending);
    updateRunControls();
}
void MainWindow::handleTaskEvent(const QString &name, const QJsonObject &data) {
    const QString eventSession = data.value("sessionId").toString();
    if (eventSession != sessionId_) return;
    const QString turnId = data.value("turnId").toString();
    if (turnId.isEmpty()) return;
    if (!turnIndices_.contains(turnId)) {
        turnIndices_.insert(turnId, turns_.size());
        turns_.push_back({turnId, {}, {}, {}, {}});
    }
    TurnDisplay &turn = turns_[turnIndices_.value(turnId)];
    if (name == "workflowRoute") {
        const QString label = data.value("routeName").toString(data.value("routeId").toString());
        const QString reason = data.value("reason").toString();
        if (turn.routeName.isEmpty()) turn.routeName = label;
        if (!label.isEmpty() || !reason.isEmpty())
            turn.decisions << (label.isEmpty() || reason.isEmpty() ? label + reason : label + "  ·  " + reason);
        if (!replayingEvents_ && renderTimer_ && !renderTimer_->isActive()) renderTimer_->start();
        return;
    }
    if (name == "turnStarted") {
        turn.routeName = data.value("routeName").toString();
        turn.prompt = data.value("prompt").toString(turn.prompt);
        turn.status = "inProgress";
        if (turn.startedAt.isEmpty()) turn.startedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if (!replayingEvents_) {
            activeSessionId_ = eventSession; activeTurnId_ = turnId; running_ = true;
            modelCallsUsed_ = 0;
            modelCallBudget_ = -1;
            updateRunControls();
        }
        if (!replayingEvents_ && renderTimer_ && !renderTimer_->isActive()) renderTimer_->start();
        return;
    }
    if (name == "turnCompleted") {
        turn.status = data.value("status").toString();
        turn.reason = data.value("reason").toString();
        if (turn.finishedAt.isEmpty()) turn.finishedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if (!replayingEvents_) {
            expandedTurns_.remove(turnId);
            running_ = false; activeTurnId_.clear();
            autoApproveTurn_ = false;
            approvalDrafts_.insert(composerSessionKey_, sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : 0);
            const QSignalBlocker blocker(approvalMode_);
            approvalMode_->setCurrentIndex(sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : 0);
            showReview({}); updateRunControls();
            queueRefresh();
            if (renderTimer_ && !renderTimer_->isActive()) renderTimer_->start();
        }
        return;
    }
    if (name != "itemStarted" && name != "itemDelta" && name != "itemCompleted") return;
    if (data.value("itemId").toString().isEmpty()) return;
    const QString itemId = turnId+":"+data.value("itemId").toString();
    const QString type = data.value("type").toString();
    if (!turn.itemIds.contains(itemId)) turn.itemIds.push_back(itemId);
    QJsonObject details = activityDetails_.value(itemId);
    if (!type.isEmpty()) details.insert("type", type);
    QJsonObject detailData = details.value("data").toObject();
    const QJsonObject update = data.value("data").toObject();
    for (auto it = update.begin(); it != update.end(); ++it) detailData.insert(it.key(), it.value());
    if (name == "itemCompleted" && !detailData.contains("status")) detailData.insert("status", "完成");
    details.insert("data", detailData); activityDetails_.insert(itemId, details);
    if (name == "itemDelta") {
        QString text = activityTexts_.value(itemId) + data.value("delta").toString();
        if (text.size() > 100000) text = text.right(100000);
        activityTexts_.insert(itemId, text);
    }
    if (!replayingEvents_ && renderTimer_ && !renderTimer_->isActive()) renderTimer_->start();
}
void MainWindow::switchComposerDraft() {
    const QString nextKey = sessionId_.isEmpty() ? QStringLiteral("project:") + projectId_ : sessionId_;
    if (nextKey == composerSessionKey_) return;
    if (!composerSessionKey_.isEmpty()) {
        composerDrafts_.insert(composerSessionKey_, composer_->toPlainText());
        attachmentDrafts_.insert(composerSessionKey_, stagedAttachments_);
        if (!(running_ && activeSessionId_ == composerSessionKey_))
            approvalDrafts_.insert(composerSessionKey_, approvalMode_->currentData().toInt());
    }
    composerSessionKey_ = nextKey;
    composer_->setPlainText(composerDrafts_.value(nextKey));
    stagedAttachments_ = attachmentDrafts_.value(nextKey);
    renderAttachmentStrip();
    sessionAutoApprove_ = !sessionId_.isEmpty()
        && request("sessionAutoApprove", {{"sessionId", sessionId_}}).toBool();
    sessionFullAutoApprove_ = !sessionId_.isEmpty()
        && request("sessionFullAutoApprove", {{"sessionId", sessionId_}}).toBool();
    const QSignalBlocker blocker(approvalMode_);
    approvalMode_->setCurrentIndex(running_ && sessionId_ == activeSessionId_
                                       ? (sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : autoApproveTurn_ ? 1 : 0)
                                       : (sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : approvalDrafts_.value(nextKey, 0)));
}
void MainWindow::updateRunControls() {
    const bool canSteer = running_ && !sessionId_.isEmpty() && sessionId_ == activeSessionId_;
    sendButton_->setText(canSteer ? "补充" : "发送");
    cancelButton_->setVisible(canSteer);
    cancelButton_->setEnabled(canSteer);
    approvalMode_->setEnabled(!projectId_.isEmpty());
    sendButton_->setToolTip(canSteer ? QStringLiteral("立即补充当前任务；下一次模型请求将看到这条指示") : QString());
    cancelButton_->setToolTip(canSteer ? QStringLiteral("停止当前会话的任务") : QString());
    composer_->setHint(canSteer ? "输入要立即加入当前任务的补充或纠正…" : "描述任务，或提出问题…");
    composerHint_->setText(canSteer ? "Ctrl+Enter 补充" : "Ctrl+Enter 发送");
    updateWelcome();
    updateAttachmentControls();
    updateModelCallCount();
    if (modelCallTimer_) {
        if (canSteer && !modelCallTimer_->isActive()) modelCallTimer_->start();
        else if (!canSteer) modelCallTimer_->stop();
    }
}
void MainWindow::updateModelCallCount(const QJsonObject &state) {
    const QJsonObject pending = state.value("pending").toObject();
    const QJsonValue used = state.contains("modelCallsUsed")
        ? state.value("modelCallsUsed") : pending.value("modelCallsUsed");
    const QJsonValue budget = state.contains("modelCallBudget")
        ? state.value("modelCallBudget") : pending.value("modelCallBudget");
    if (used.isDouble()) modelCallsUsed_ = used.toInt();
    if (budget.isDouble()) modelCallBudget_ = budget.toInt();
    const bool visible = running_ && !sessionId_.isEmpty() && sessionId_ == activeSessionId_;
    modelCallCount_->setVisible(visible);
    if (!visible) {
        modelCallsUsed_ = -1;
        modelCallBudget_ = -1;
        return;
    }
    modelCallCount_->setText(QStringLiteral("本轮模型调用 %1 次")
        .arg(modelCallsUsed_ >= 0 ? QString::number(modelCallsUsed_) : QStringLiteral("…")));
    modelCallCount_->setToolTip(QStringLiteral("只显示已使用次数；任务由模型根据结果决定何时结束，可随时停止。"));
}
void MainWindow::queueRefresh() {
    if (refreshQueued_) return;
    refreshQueued_ = true;
    QTimer::singleShot(0, this, [this]() {
        refreshQueued_ = false;
        refreshSessions(); refreshSchedules(); refreshMessages(); refreshPending(); refreshUsage(); refreshJobs(); refreshKeyStatus();
    });
}
void MainWindow::refreshUsage() {
    if (sessionId_.isEmpty()) { usage_->clear(); return; }
    const auto u = request("usage", {{"sessionId", sessionId_}}).toObject();
    const auto in=u.value("input").toInteger(), out=u.value("output").toInteger();
    usage_->setText((in || out || !messages_.isEmpty())
        ? QString("输入 %1  ·  输出 %2 token%3").arg(in).arg(out).arg(u.value("complete").toBool() ? "" : " *") : QString());
    usage_->setToolTip("本会话累计用量，星号表示部分模型未提供用量。");
}
void MainWindow::refreshJobs() {
    jobs_ = sessionId_.isEmpty() ? QJsonArray{} : request("jobs", {{"sessionId", sessionId_}}).toArray();
    if (chat_) renderChat();
}
void MainWindow::toggleJobViewer(const QString &jobId) {
    if (jobId.isEmpty()) return;
    QProcess *existing = jobViewers_.value(jobId, nullptr);
    if (existing && existing->state() != QProcess::NotRunning) {
        existing->terminate();
        QPointer<QProcess> viewer(existing);
        QTimer::singleShot(1500, this, [viewer]() {
            if (viewer && viewer->state() != QProcess::NotRunning) viewer->kill();
        });
        renderChat();
        return;
    }
    const QString program = QCoreApplication::applicationDirPath() + QStringLiteral("/workbench-progress")
#ifdef Q_OS_WIN
        + QStringLiteral(".exe")
#endif
        ;
    if (!QFileInfo::exists(program)) {
        QMessageBox::warning(this, QStringLiteral("进度窗口"), QStringLiteral("找不到进度窗口程序：") + program);
        return;
    }
    auto *viewer = new QProcess(this);
    viewer->setProgram(program);
    viewer->setArguments({QStringLiteral("--socket"), backend_.socketName(),
                          QStringLiteral("--job"), jobId});
    connect(viewer, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, viewer, jobId](int, QProcess::ExitStatus) {
        if (jobViewers_.value(jobId) == viewer) jobViewers_.remove(jobId);
        viewer->deleteLater();
        if (chat_) renderChat();
    });
    viewer->start();
    if (!viewer->waitForStarted(3000)) {
        QMessageBox::warning(this, QStringLiteral("进度窗口"), QStringLiteral("无法启动进度窗口：") + viewer->errorString());
        viewer->deleteLater();
        return;
    }
    jobViewers_.insert(jobId, viewer);
    renderChat();
}
void MainWindow::showDetails(const QString &title, const QString &content) {
    QDialog dialog(this); dialog.setWindowTitle(title); dialog.resize(850, 620);
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QPlainTextEdit(&dialog); text->setReadOnly(true); text->setPlainText(content);
    QFont mono("Cascadia Code"); mono.setStyleHint(QFont::Monospace); mono.setPointSize(10); text->setFont(mono);
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons); dialog.exec();
}
void MainWindow::showProcessItem(const QString &itemId) {
    const QJsonObject detail = activityDetails_.value(itemId);
    if (detail.isEmpty()) return;
    const QString type = detail.value("type").toString();
    const QJsonObject data = detail.value("data").toObject();
    if (type == "fileChange" || data.contains("diff") || data.contains("newContent")) {
        showDetails("文件变更 · " + data.value("path").toString(data.value("target").toString()),
                    safeOutput(data.value("diff").toString(activityTexts_.value(itemId))));
        return;
    }
    QString body;
    if (type == "assistant") body = data.value("text").toString(activityTexts_.value(itemId));
    else {
        const QJsonObject args = data.value("arguments").toObject();
        if (!args.isEmpty()) body += "参数：\n" + QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Indented)) + "\n";
        body += "结果：\n" + data.value("result").toString(activityTexts_.value(itemId));
        if (!data.value("error").toString().isEmpty()) body += "\n错误：" + data.value("error").toString();
    }
    showDetails(type == "assistant" ? QStringLiteral("助手中间回复") : toolLabel(data), safeOutput(body));
}
void MainWindow::openWorkflow(const QString &turnId) {
    if (projectId_.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("工作流"), QStringLiteral("请先选择一个项目。"));
        return;
    }
    auto *editor = new WorkflowEditor(backend_, projectId_, sessionId_, turnId, this);
    editor->show();
    editor->raise();
    editor->activateWindow();
}
void MainWindow::showReview(const QJsonObject &pending) {
    pending_ = pending;
    const bool active = !pending.isEmpty();
    const bool question = pending.value("name").toString() == "ask_user";
    const bool modelBudget = pending.value("name").toString() == "model_budget";
    const bool fileConflict = pending.value("name").toString() == "file_conflict";
    const bool commandConflict = pending.value("name").toString() == "command_conflict";
    const bool conflict = fileConflict || commandConflict;
    const bool explicitApproval = conflict || pending.value("requiresExplicitApproval").toBool();
    const QString pendingName = pending.value("name").toString();
    const bool exactCommandScope = explicitApproval
        && (pendingName == "run_command" || pendingName == "start_background_job");
    const bool scopeApproval = active && !question && !conflict && !modelBudget
        && (!explicitApproval || exactCommandScope);
    approveButton_->setEnabled(active); rejectButton_->setEnabled(active && !question);
    rejectButton_->setVisible(!question); answerBox_->setVisible(question);
    approveTurnButton_->setVisible(scopeApproval);
    approveTurnButton_->setEnabled(scopeApproval);
    approveSessionButton_->setVisible(scopeApproval);
    approveSessionButton_->setEnabled(scopeApproval);
    approveTurnButton_->setText(exactCommandScope ? QStringLiteral("本次回答批准同程序")
                                                 : QStringLiteral("本次回答自动批准"));
    approveSessionButton_->setText(exactCommandScope ? QStringLiteral("本会话批准同程序")
                                                    : QStringLiteral("本会话自动批准"));
    const bool critical = pending.value("confirmationTotal").toInt() > 0;
    approveAllSessionButton_->setVisible(active && !question && !modelBudget && !critical);
    approveAllSessionButton_->setEnabled(active && !question && !modelBudget && !critical);
    if (critical || pendingName=="external_source") {
        approveTurnButton_->hide(); approveSessionButton_->hide();
    }
    approvalScopeHint_->setVisible(active && !question);
    approveButton_->setText(critical ? QStringLiteral("确认 %1/%2")
                                               .arg(pending.value("confirmationStep").toInt())
                                               .arg(pending.value("confirmationTotal").toInt())
                                      : modelBudget ? QStringLiteral("继续 20 次")
                                      : question ? QStringLiteral("发送回答")
                                      : conflict ? QStringLiteral("确认等待并继续") : QStringLiteral("批准一次"));
    rejectButton_->setText(modelBudget ? QStringLiteral("停止本轮")
                                     : fileConflict ? QStringLiteral("取消本次写入")
                                     : commandConflict ? QStringLiteral("取消本次命令") : QStringLiteral("拒绝"));
    reviewPanel_->setVisible(active);
    adjustComposer();
    if (!active) { answerBox_->clear(); return; }
    const QString name = pending.value("name").toString();
    const QString agent = pending.value("agentName").toString();
    const QString agentLine = agent.isEmpty() ? QString() : QStringLiteral("执行智能体：") + agent + '\n';
    const QString reason = pending.value("riskReason").toString().trimmed();
    const QString riskLine = reason.isEmpty() ? QString() : QStringLiteral("需确认的原因：") + reason + "\n\n";
    if (name=="external_source") {
        reviewTitle_->setText("待批准调用  ·  "+pending.value("title").toString());
        review_->setPlainText(riskLine+agentLine+"目标  "+pending.value("target").toString()
                              +"\n\n请求参数\n"+pending.value("command").toString());
        approvalScopeHint_->setText(pending.value("approvalScopeHint").toString());
        approveAllSessionButton_->hide();
        return;
    }
    if (modelBudget) {
        const int used = pending.value("modelCallsUsed").toInt(modelCallsUsed_);
        const int budget = pending.value("modelCallBudget").toInt(modelCallBudget_);
        const QString context = pending.value("title").toString(pending.value("target").toString());
        reviewTitle_->setText(QStringLiteral("模型调用达到检查点 · 任务已暂停"));
        review_->setPlainText(agentLine
            + QStringLiteral("本轮模型调用：%1 / %2 次\n当前状态：暂停，等待你的选择；任务尚未失败。")
                  .arg(used >= 0 ? QString::number(used) : QStringLiteral("未知"),
                       budget > 0 ? QString::number(budget) : QStringLiteral("未知"))
            + (context.isEmpty() ? QString() : QStringLiteral("\n当前任务：") + context));
        approvalScopeHint_->setText(QStringLiteral("“继续 20 次”仅增加本轮模型调用额度，随后自动继续；不会批准文件写入或命令。“停止本轮”会中断当前任务。"));
    } else if (question) {
        reviewTitle_->setText(agent.isEmpty() ? QStringLiteral("智能体需要你的回答")
                                              : QStringLiteral("%1 需要你的回答").arg(agent));
        review_->setPlainText(pending.value("target").toString());
        answerBox_->clear();
        for (const auto &option : pending.value("options").toArray()) {
            const QString label = option.isObject() ? option.toObject().value("label").toString() : option.toString();
            if (!label.isEmpty()) answerBox_->addItem(label);
        }
        answerBox_->setCurrentIndex(-1); answerBox_->setEditText(""); answerBox_->setFocus();
    } else if (conflict) {
        const QString path = pending.value("target").toString();
        reviewTitle_->setText((fileConflict ? QStringLiteral("文件写入冲突 · ")
                                           : QStringLiteral("命令执行冲突 · ")) + path);
        review_->setPlainText(riskLine + agentLine
            + QStringLiteral("当前任务请求：%1\n项目目录：%2\n当前轮次：%3\n\n另一任务正在占用该写入范围：\n会话：%4\n轮次：%5\n操作：%6")
                  .arg(path, pending.value("workspaceRoot").toString(),
                       pending.value("turnId").toString(),
                       pending.value("conflictingSessionId").toString(),
                       pending.value("conflictingTurnId").toString(),
                       pending.value("conflictingItemId").toString()));
        approvalScopeHint_->setText(fileConflict
            ? QStringLiteral("确认后会等待另一任务释放文件锁，再重新读取并核对版本；若内容已变化，不会直接覆盖。也可开启本会话全部免审批，后续冲突仍会复核版本。")
            : QStringLiteral("确认后会等待同项目的文件写入或命令完成，再按当前审批规则处理本次命令。也可开启本会话全部免审批；命令仍可能修改项目内外文件。"));
    } else if (name == "write_file" || name == "apply_patch") {
        const QString path = pending.value("target").toString();
        const bool isNewFile = pending.value("isNewFile").toBool();
        reviewTitle_->setText((name == "write_file" ? (isNewFile ? QStringLiteral("待批准创建文件 · ")
                                                               : QStringLiteral("待批准写入文件 · "))
                                                   : QStringLiteral("待批准应用补丁 · ")) + path);
        const QString providedDiff = pending.value("diff").toString();
        const QString preview = isNewFile && pending.value("newContent").toString().isEmpty()
            ? QStringLiteral("将创建一个空文件（0 字节）。")
            : providedDiff.isEmpty() ? diffText(pending.value("oldContent").toString(), pending.value("newContent").toString()) : providedDiff;
        review_->setPlainText(riskLine + agentLine + QStringLiteral("操作：%1\n目标文件：%2\n项目内相对路径：%3\n\n改动预览（- 删除，+ 新增）：\n%4")
                                  .arg(name == "write_file" ? (isNewFile ? QStringLiteral("创建文件") : QStringLiteral("写入文件内容"))
                                                              : QStringLiteral("应用局部补丁"),
                                       pending.value("absoluteTarget").toString(path), path, preview));
        const QString itemId = pending.value("turnId").toString()+":"+pending.value("itemId").toString();
        if (!pending.value("itemId").toString().isEmpty()) {
            QJsonObject details = activityDetails_.value(itemId);
            QJsonObject data = details.value("data").toObject();
            data.insert("path", pending.value("target")); data.insert("diff", preview);
            details.insert("type", "fileChange"); details.insert("data", data);
            activityDetails_.insert(itemId, details);
            if (renderTimer_ && !renderTimer_->isActive()) renderTimer_->start();
        }
    } else if (name == "run_command" || name == "start_background_job") {
        const QString shell = pending.value("shell").toString();
        const bool background = name == "start_background_job";
        reviewTitle_->setText(background
            ? QStringLiteral("待批准启动后台任务 · ") + pending.value("title").toString()
            : QStringLiteral("待批准运行命令 · ")
                + (shell.isEmpty() ? QStringLiteral("系统默认解释器") : shell));
        review_->setPlainText(riskLine + QStringLiteral("即将执行的完整命令：\n%1\n\n").arg(pending.value("command").toString())
                                  + agentLine + QStringLiteral("操作：%1\n解释器：%2\n工作目录：%3\n最长运行：%4 秒")
                                  .arg(background ? QStringLiteral("启动独立于当前对话轮次的后台任务")
                                                  : QStringLiteral("运行命令"))
                                  .arg(shell.isEmpty() ? QStringLiteral("系统默认") : shell,
                                       pending.value("target").toString())
                                  .arg(pending.value("timeoutMs").toInt(120000) / 1000));
    } else {
        reviewTitle_->setText(QStringLiteral("待确认操作 · ") + name);
        review_->setPlainText(riskLine + agentLine + QStringLiteral("操作类型：%1\n目标：%2")
                                  .arg(name, pending.value("target").toString()));
    }
    if (!question && !modelBudget && !conflict) {
        QString scope = critical
            ? QStringLiteral("此命令需连续确认三次，任何一步拒绝即取消。自动批准与同程序授权均不能跳过。")
            : exactCommandScope
            ? QStringLiteral("同程序授权按可执行程序名匹配，参数变化也生效。会话免审批还会放行其他高风险操作，破坏系统或软件关键文件仍需三次确认。")
            : explicitApproval
                ? QStringLiteral("此操作风险较高，可批准一次或开启本会话免审批。破坏系统或软件关键文件仍需三次确认。")
                : QStringLiteral("本次回答自动批准在本轮结束时失效，本会话自动批准可在输入框关闭。两者仅覆盖普通操作，命令可能访问项目外路径。");
        if (name == "start_background_job")
            scope += QStringLiteral("\n后台任务启动后可关闭进度窗口；需在进度窗口明确取消。关闭后端会停止任务。");
        approvalScopeHint_->setText(scope);
    }
}
void MainWindow::addProject() {
    const QString path = QFileDialog::getExistingDirectory(this, "选择项目目录"); if (path.isEmpty()) return;
    const QString id = request("addProject", {{"path", path}}).toString();
    if (!id.isEmpty()) { projectId_ = id; sessionId_.clear(); refresh(); }
}
void MainWindow::addSession(QString targetProject) {
    if (targetProject.isEmpty()) {
        if (projectId_.isEmpty()) addProject();
        targetProject = projectId_;
    }
    if (targetProject.isEmpty()) return;
    const QString id = request("addSession", {{"projectId", targetProject}, {"title", "新对话"},
                                               {"providerId", providerCombo_->currentData().toString()}}).toString();
    if (id.isEmpty()) return;
    const bool changedProject = targetProject != projectId_;
    projectId_ = targetProject;
    sessionId_ = id;
    search_->clear(); tabs_->setCurrentIndex(0); collapsedProjects_.remove(projectId_);
    refreshSessions();
    if (changedProject) { refreshFiles(); refreshSchedules(); }
    refreshMessages(); refreshEvents(); refreshPending(); refreshUsage(); refreshJobs(); updateRunControls();
    composer_->setFocus();
}
void MainWindow::openProjectFolder(const QString &id, const QString &path) {
    const QFileInfo folder(path);
    if (folder.isAbsolute() && folder.isDir()) {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            QMessageBox::warning(this, "无法打开目录", "未能启动文件管理器。可右键复制项目路径后手动打开。");
        return;
    }
    QMessageBox missing(QMessageBox::Warning, "项目目录不可用",
                        "目录不存在或无法访问。如果项目已移动，请重新选择目录。",
                        QMessageBox::Cancel, this);
    missing.setTextFormat(Qt::PlainText);
    missing.setInformativeText(QDir::toNativeSeparators(path));
    auto *choose = missing.addButton("更改项目目录…", QMessageBox::ActionRole);
    missing.setDefaultButton(QMessageBox::Cancel);
    missing.exec();
    if (missing.clickedButton() == choose) changeProjectPath(id, folder.absolutePath());
}
void MainWindow::showNavigationMenu(const QPoint &position) {
    const auto *item = navigation_->itemAt(position);
    if (!item) return;
    // The tree can refresh while the popup is open. Capture values only.
    const QString projectId = item->data(0, Qt::UserRole).toString();
    const QString sessionId = item->data(0, Qt::UserRole + 1).toString();
    const QString name = item->data(0, Qt::UserRole + 2).toString();
    const auto *group = item->parent() ? item->parent() : item;
    const QString path = group->data(0, projectPathRole).toString();
    auto *menu = new QMenu(this);
    menu->setObjectName("navigationMenu");
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    const auto icon = [](const QString &glyph) { return WorkbenchIcons::icon(glyph,chat::ink()); };
    if (sessionId.isEmpty())
        menu->addAction(icon("compose"), "新建会话", this, [this, projectId]{ addSession(projectId); });
    else
        menu->addAction(icon("branch"), "分支到新聊天", this, [this, sessionId]{ branchSession(sessionId); });
    menu->addSeparator();
#ifdef Q_OS_WIN
    const auto openLabel = QStringLiteral("在资源管理器中打开");
#else
    const auto openLabel = QStringLiteral("在文件管理器中打开");
#endif
    auto *open = menu->addAction(icon("folder"), openLabel, this,
                                 [this, projectId, path]{ openProjectFolder(projectId, path); });
    open->setObjectName("openProjectFolderAction");
    auto *copy = menu->addAction(icon("copy"), "复制项目路径", this, [this, path] {
        QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(path));
        statusBar()->showMessage("已复制项目路径", 2000);
    });
    copy->setObjectName("copyProjectPathAction");
    copy->setEnabled(!path.isEmpty());
    menu->addSeparator();
    if (sessionId.isEmpty()) {
        menu->addAction(icon("rename"), "重命名项目", this, [this, projectId, name]{ renameProject(projectId, name); });
        menu->addAction(icon("folderPlus"), "更改项目目录…", this, [this, projectId, path]{ changeProjectPath(projectId, path); });
        menu->addSeparator();
        menu->addAction(icon("trash"), "删除项目记录…", this, [this, projectId, name]{ deleteProject(projectId, name); });
    } else {
        menu->addAction(icon("rename"), "重命名会话", this, [this, sessionId, name]{ renameSession(sessionId, name); });
        menu->addSeparator();
        menu->addAction(icon("trash"), "删除会话…", this, [this, sessionId, name]{ deleteSession(sessionId, name); });
    }
    menu->popup(navigation_->viewport()->mapToGlobal(position));
}
void MainWindow::renameProject(const QString &id, const QString &currentName) {
    bool accepted = false;
    const QString name = QInputDialog::getText(this, "重命名项目", "项目名称", QLineEdit::Normal, currentName, &accepted).trimmed();
    if (!accepted || name.isEmpty() || name == currentName) return;
    if (request("renameProject", {{"projectId", id}, {"name", name}}).toBool()) refreshProjects();
}
void MainWindow::changeProjectPath(const QString &id, const QString &currentPath) {
    const QString path = QFileDialog::getExistingDirectory(this, "选择新的项目目录", currentPath);
    if (path.isEmpty() || path == currentPath) return;
    if (request("updateProject", {{"projectId", id}, {"path", path}}).toBool()) {
        refreshProjects(); refreshFiles();
    }
}
void MainWindow::deleteProject(const QString &id, const QString &name) {
    if (QMessageBox::warning(this, "删除项目记录", "删除「" + name
            + "」在工作台中的所有会话、历史和定时任务？\n\n磁盘上的项目文件不会删除。",
            QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (request("deleteProject", {{"projectId", id}}).toBool()) {
        if (projectId_ == id) { projectId_.clear(); sessionId_.clear(); }
        refresh();
        updateRunControls();
    }
}
void MainWindow::renameSession(const QString &id, const QString &currentTitle) {
    bool accepted = false;
    const QString title = QInputDialog::getText(this, "重命名会话", "会话标题", QLineEdit::Normal, currentTitle, &accepted).trimmed();
    if (!accepted || title.isEmpty() || title == currentTitle) return;
    if (request("renameSession", {{"sessionId", id}, {"title", title}}).toBool()) refreshSessions();
}
void MainWindow::deleteSession(const QString &id, const QString &title) {
    if (QMessageBox::warning(this, "删除会话", "删除「" + title + "」及其全部本地消息与运行历史？",
                             QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (request("deleteSession", {{"sessionId", id}}).toBool()) {
        composerDrafts_.remove(id); approvalDrafts_.remove(id);
        if (sessionId_ == id) sessionId_.clear();
        refresh();
        updateRunControls();
    }
}
void MainWindow::branchSession(const QString &sourceSessionId, const QString &throughMessageId) {
    if (sourceSessionId.isEmpty()) return;
    QJsonObject params{{"sessionId", sourceSessionId}};
    if (!throughMessageId.isEmpty()) {
        bool valid = false;
        const qint64 id = throughMessageId.toLongLong(&valid);
        if (!valid || id <= 0) return;
        params.insert("throughMessageId", static_cast<double>(id));
    }
    const QString newId = request("branchSession", params).toString();
    if (newId.isEmpty()) return;
    const QString sourceProject = request("session", {{"id", sourceSessionId}}).toObject().value("projectId").toString();
    if (!sourceProject.isEmpty()) projectId_ = sourceProject;
    sessionId_ = newId;
    refresh();
    composer_->setFocus();
    statusBar()->showMessage("已创建分支会话，可继续输入任务", 6000);
}
void MainWindow::addSchedule() {
    if (projectId_.isEmpty()) { addProject(); if (projectId_.isEmpty()) return; }
    QDialog dialog(this); dialog.setWindowTitle("创建项目定时任务"); dialog.resize(510, 360);
    auto *layout = new QVBoxLayout(&dialog); auto *form = new QFormLayout;
    auto *name = new QLineEdit(&dialog); auto *prompt = new QPlainTextEdit(&dialog); prompt->setPlaceholderText("每次运行时交给模型的任务"); prompt->setFixedHeight(105);
    auto *interval = new QSpinBox(&dialog); interval->setRange(1, 10080); interval->setValue(1440); interval->setSuffix(" 分钟");
    form->addRow("名称", name); form->addRow("任务内容", prompt); form->addRow("运行间隔", interval);
    auto *preview = new QPushButton("查看定时任务的工作流", &dialog);
    form->addRow(preview);
    connect(preview,&QPushButton::clicked,&dialog,[this,prompt,&dialog]{
        WorkflowDesigner designer(backend_,&dialog);
        designer.previewInput(prompt->toPlainText(),true,projectId_); designer.exec();
        refreshProviders();
    });
    layout->addLayout(form);
    layout->addWidget(new QLabel("规则属于当前项目，并链接到当前会话。后台运行默认拒绝写入与命令操作。", &dialog));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    const QString id = request("addSchedule", {{"projectId", projectId_}, {"sourceSessionId", sessionId_}, {"name", name->text()}, {"prompt", prompt->toPlainText()}, {"providerId", providerCombo_->currentData().toString()}, {"intervalMinutes", interval->value()}}).toString();
    if (!id.isEmpty()) { refreshSchedules(); statusBar()->showMessage("定时规则已保存；桌面关闭后的触发需配置系统计划任务", 10000); }
}
void MainWindow::editPrompts() {
    QDialog dialog(this); dialog.setWindowTitle("系统提示词与项目规则"); dialog.resize(770, 620);
    auto *layout = new QVBoxLayout(&dialog); auto *tabs = new QTabWidget(&dialog);
    auto *base = new QPlainTextEdit(&dialog); base->setPlainText(request("getPrompt", {{"scope", "base"}}).toString()); tabs->addTab(base, "基础提示词");
    auto *global = new QPlainTextEdit(&dialog); global->setPlainText(request("getPrompt", {{"scope", "global"}}).toString()); tabs->addTab(global, "全局提示词");
    auto *project = new QPlainTextEdit(&dialog); project->setPlainText(request("getPrompt", {{"scope", "project"}, {"projectId", projectId_}}).toString()); tabs->addTab(project, "当前项目规则");
    auto *preview = new QPlainTextEdit(&dialog); preview->setReadOnly(true); preview->setPlainText(request("getEffectivePrompt", {{"projectId", projectId_}}).toString()); tabs->addTab(preview, "系统上下文预览");
    layout->addWidget(tabs);
    auto *promptHint = new QLabel("预览展示当前设置；运行中的任务使用启动时版本。基础 → 工作区 → 全局 → 项目 → AGENTS.override.md 或 AGENTS.md → CODEBUDDY.md；工具定义和权限由后端控制。", &dialog);
    promptHint->setWordWrap(true); layout->addWidget(promptHint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); layout->addWidget(buttons);
    auto *reset = buttons->addButton("恢复默认基础提示词", QDialogButtonBox::ResetRole);
    auto *showPreview = buttons->addButton("预览编辑结果", QDialogButtonBox::ActionRole);
    connect(reset, &QPushButton::clicked, &dialog, [this, base]() { base->setPlainText(request("getDefaultBasePrompt").toString()); });
    connect(showPreview, &QPushButton::clicked, &dialog, [this, base, global, project, preview, tabs]() {
        preview->setPlainText(request("previewPrompt", {{"projectId", projectId_}, {"base", base->toPlainText()}, {"global", global->toPlainText()}, {"projectRules", project->toPlainText()}}).toString());
        tabs->setCurrentWidget(preview);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [this, base, global, project, &dialog]() {
        if (base->toPlainText().size() > 20000 || global->toPlainText().size() > 20000 || project->toPlainText().size() > 20000) {
            QMessageBox::warning(&dialog, "提示词过长", "每层提示词最多 20000 字。"); return;
        }
        const bool ok = request("setPrompt", {{"scope", "base"}, {"text", base->toPlainText()}}).toBool()
            && request("setPrompt", {{"scope", "global"}, {"text", global->toPlainText()}}).toBool()
            && (projectId_.isEmpty() || request("setPrompt", {{"scope", "project"}, {"projectId", projectId_}, {"text", project->toPlainText()}}).toBool());
        if (ok) dialog.accept();
        else QMessageBox::warning(&dialog, "保存失败", backend_.lastError());
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}
bool MainWindow::supportsAttachmentMime(const QString &mime) const {
    if (mime.startsWith("text/") || mime == "application/json" || mime == "application/xml"
        || mime == "application/x-yaml" || mime == "application/javascript") return true;
    QJsonObject profile = providerProfiles_.value(providerCombo_->currentData().toString());
    if (running_ && sessionId_ == activeSessionId_) {
        const QJsonObject active = activeTasks_.value(sessionId_);
        if (active.contains("modalities")) {
            profile.insert("modalities", active.value("modalities"));
            profile.insert("kind", active.value("providerKind"));
        }
    }
    const QJsonArray modalities = profile.value("modalities").toArray();
    if (mime.startsWith("image/"))
        return modalities.contains("image") && profile.value("kind").toString() != "ollama";
    if (mime.startsWith("video/"))
        return modalities.contains("video") && profile.value("kind").toString() == "openai";
    return false;
}
void MainWindow::updateAttachmentControls() {
    if (!providerCombo_ || !sendButton_) return;
    const bool imageAllowed = supportsAttachmentMime("image/png");
    if (screenshotButton_) {
        screenshotButton_->setEnabled(imageAllowed);
        screenshotButton_->setToolTip(imageAllowed ? "最小化工作台并截取主屏幕" : "当前模型不支持图片输入；请切换到图文模型");
    }
    if (attachButton_) attachButton_->setToolTip(imageAllowed ? "选择图片、视频或文本文件" : "当前模型可附加文本文件；图片和视频需切换多模态模型");
    QString incompatible;
    for (const DraftAttachment &attachment : stagedAttachments_) {
        QString mime = attachment.mime;
        if (mime.isEmpty() && !attachment.path.isEmpty()) mime = QMimeDatabase().mimeTypeForFile(attachment.path).name();
        if (!supportsAttachmentMime(mime)) { incompatible = attachment.name; break; }
    }
    if (attachmentWarning_) {
        attachmentWarning_->setVisible(!incompatible.isEmpty());
        attachmentWarning_->setText("当前模型无法读取“" + incompatible + "”。请切换到支持该模态的模型，或移除附件。");
    }
    sendButton_->setEnabled(incompatible.isEmpty() && !providerCombo_->currentData().toString().isEmpty());
    if (!incompatible.isEmpty()) sendButton_->setToolTip("先切换模型或移除不兼容附件");
    else sendButton_->setToolTip(running_ && sessionId_ == activeSessionId_
                                    ? "立即补充当前任务，下一次模型请求将看到这条指示"
                                    : providerCombo_->currentIndex()<0 ? "请在能力中心连接模型" : "发送消息  Ctrl+Enter");
}
void MainWindow::stageFile(const QString &path) {
    const QFileInfo info(path);
    if (!info.isFile() || info.size() == 0 || info.size() > 20 * 1024 * 1024) {
        QMessageBox::warning(this, "附件不可用", "请选择非空且不超过 20 MiB 的本地文件。"); return;
    }
    const QString mime = QMimeDatabase().mimeTypeForFile(info).name();
    if (!supportsAttachmentMime(mime)) {
        const QString reason = mime.startsWith("image/") ? "图片" : mime.startsWith("video/") ? "视频" : "这种二进制文件";
        QMessageBox::information(this, "当前模型无法读取附件", "当前模型不能读取" + reason + "。请选择支持该模态的模型；文本文件仍可附加。");
        return;
    }
    for (const DraftAttachment &attachment : stagedAttachments_)
        if (attachment.path == info.absoluteFilePath()) { statusBar()->showMessage("此文件已经在输入框中", 4000); return; }
    if (stagedAttachments_.size() >= 10) { QMessageBox::information(this, "附件过多", "一条消息最多添加 10 个附件。"); return; }
    stagedAttachments_.push_back({info.fileName(), mime, info.absoluteFilePath(), {}});
    renderAttachmentStrip();
}
void MainWindow::stageImage(const QByteArray &png) {
    if (!supportsAttachmentMime("image/png")) {
        QMessageBox::information(this, "当前模型不支持图片", "请先在顶部切换到图文模型，再粘贴图片或截图。");
        return;
    }
    if (png.isEmpty() || png.size() > 20 * 1024 * 1024) {
        QMessageBox::warning(this, "图片不可用", "图片不能为空或超过 20 MiB。"); return;
    }
    if (stagedAttachments_.size() >= 10) { QMessageBox::information(this, "附件过多", "一条消息最多添加 10 个附件。"); return; }
    const QString name = "截图-" + QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss") + ".png";
    stagedAttachments_.push_back({name, "image/png", {}, png});
    renderAttachmentStrip();
}
void MainWindow::renderAttachmentStrip() {
    if (!attachmentStrip_) return;
    auto *layout = qobject_cast<QHBoxLayout *>(attachmentStrip_->layout());
    if (!layout) {
        layout = new QHBoxLayout(attachmentStrip_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
    }
    while (auto *item = layout->takeAt(0)) { delete item->widget(); delete item; }
    for (int i = 0; i < stagedAttachments_.size(); ++i) {
        const DraftAttachment attachment = stagedAttachments_.at(i);
        auto *chip = new QPushButton(attachmentStrip_);
        chip->setText(" "+chip->fontMetrics().elidedText(attachment.name,Qt::ElideMiddle,125).replace("&","&&")+"   ×");
        chip->setCursor(Qt::PointingHandCursor); chip->setFixedHeight(54);
        chip->setObjectName("attachmentChip");
        chip->setToolTip("移除附件：" + attachment.name);
        QPixmap image;
        if (!attachment.bytes.isEmpty()) image.loadFromData(attachment.bytes);
        else if (!attachment.path.isEmpty() && attachment.mime.startsWith("image/")) image.load(attachment.path);
        if (!image.isNull()) { chip->setIcon(QIcon(image.scaled(80,80,Qt::KeepAspectRatio,Qt::SmoothTransformation))); chip->setIconSize({40,40}); }
        else chip->setIcon(WorkbenchIcons::icon("files",chat::accent()));
        connect(chip, &QPushButton::clicked, this, [this, i]() {
            if (i < stagedAttachments_.size()) stagedAttachments_.removeAt(i);
            renderAttachmentStrip();
        });
        layout->addWidget(chip);
    }
    layout->addStretch();
    attachmentScroll_->setVisible(!stagedAttachments_.isEmpty());
    adjustComposer();
    updateAttachmentControls();
}
void MainWindow::sendMessage() {
    if (!sendButton_->isEnabled() || composer_->isComposing()) return;
    const QVector<DraftAttachment> pendingAttachments = stagedAttachments_;
    const QString originalDraftKey = composerSessionKey_;
    const QString entered = composer_->toPlainText().trimmed();
    const QString text = entered.isEmpty() && !pendingAttachments.isEmpty() ? QStringLiteral("请分析附件。") : entered;
    if (text.isEmpty()) return;
    const auto upload = [this, &pendingAttachments]() -> QJsonArray {
        QJsonArray ids;
        for (const DraftAttachment &attachment : pendingAttachments) {
            QJsonObject params{{"sessionId", sessionId_}, {"fileName", attachment.name}};
            if (!attachment.path.isEmpty()) params.insert("sourcePath", attachment.path);
            else { params.insert("dataBase64", QString::fromLatin1(attachment.bytes.toBase64())); params.insert("mime", attachment.mime); }
            const QJsonObject item = request("uploadAttachment", params).toObject();
            if (item.value("id").toString().isEmpty()) return {};
            ids.append(item.value("id"));
        }
        return ids;
    };
    const int selectedApprovalMode = approvalMode_->currentData().toInt();
    if (running_ && sessionId_ == activeSessionId_) {
        const QJsonArray ids = upload();
        if (ids.size() != pendingAttachments.size()) { QMessageBox::warning(this, "附件上传失败", backend_.lastError()); return; }
        if (request("steer", {{"sessionId", sessionId_}, {"turnId", activeTurnId_}, {"text", text}, {"attachmentIds", ids}}).isObject()) {
            composer_->clear(); composerDrafts_.remove(composerSessionKey_);
            stagedAttachments_.clear(); attachmentDrafts_.remove(composerSessionKey_); renderAttachmentStrip();
            statusBar()->showMessage("补充内容已加入当前任务", 5000);
        }
        return;
    }
    if (projectId_.isEmpty()) { addProject(); if (projectId_.isEmpty()) return; }
    if (sessionId_.isEmpty()) {
        sessionId_ = request("addSession", {{"projectId", projectId_}, {"title", text.left(40)}, {"providerId", providerCombo_->currentData().toString()}}).toString();
        if (sessionId_.isEmpty()) return;
        approvalDrafts_.insert(sessionId_, selectedApprovalMode);
        refreshSessions();
    } else if (messages_.isEmpty() && request("session", {{"id", sessionId_}}).toObject().value("title").toString() == "新对话") {
        request("renameSession", {{"sessionId", sessionId_}, {"title", text.left(40)}});
        refreshSessions();
    }
    if (stagedAttachments_.isEmpty() && !pendingAttachments.isEmpty()) {
        stagedAttachments_ = pendingAttachments;
        attachmentDrafts_.insert(composerSessionKey_, pendingAttachments);
        renderAttachmentStrip();
    }
    if (composer_->toPlainText().isEmpty() && !entered.isEmpty()) {
        composer_->setPlainText(entered);
        composerDrafts_.insert(composerSessionKey_, entered);
    }
    const int approvalMode = selectedApprovalMode;
    const bool autoApprove = approvalMode == 1;
    const bool sessionGrant = approvalMode == 2 || approvalMode == 3;
    const bool fullGrant = approvalMode == 3;
    if (sessionAutoApprove_ != sessionGrant || sessionFullAutoApprove_ != fullGrant) {
        const bool changed = fullGrant
            ? request("setSessionFullAutoApprove", {{"sessionId", sessionId_}, {"enabled", true}}).toBool()
            : request("setSessionAutoApprove", {{"sessionId", sessionId_}, {"enabled", sessionGrant}}).toBool();
        if (!changed) return;
        sessionAutoApprove_ = sessionGrant;
        sessionFullAutoApprove_ = fullGrant;
    }
    const QString providerId = providerCombo_->currentData().toString();
    const QJsonArray attachmentIds = upload();
    if (attachmentIds.size() != pendingAttachments.size()) {
        QMessageBox::warning(this, "附件上传失败", backend_.lastError()); return;
    }
    const QJsonObject turn = request("start", {{"sessionId", sessionId_}, {"prompt", text},
                                               {"providerId", providerId},
                                               {"autoApprove", autoApprove},
                                               {"attachmentIds", attachmentIds}}).toObject();
    if (turn.value("turnId").toString().isEmpty()) {
        QMessageBox::warning(this, "任务未启动", backend_.lastError());
        return;
    }
    if (!turn.value("turnId").toString().isEmpty()) {
        composer_->clear(); composerDrafts_.remove(composerSessionKey_);
        stagedAttachments_.clear(); attachmentDrafts_.remove(composerSessionKey_);
        attachmentDrafts_.remove(originalDraftKey); composerDrafts_.remove(originalDraftKey);
        renderAttachmentStrip();
        running_ = true; activeSessionId_ = sessionId_;
        activeTurnId_ = turn.value("turnId").toString();
        autoApproveTurn_ = autoApprove;
        sessionAutoApprove_ = sessionGrant;
        sessionFullAutoApprove_ = fullGrant;
        updateRunControls(); refreshMessages();
    }
}
void MainWindow::decide(bool accepted) {
    if (pending_.isEmpty()) return;
    if (pending_.value("name").toString() == "model_budget") {
        const QJsonObject params{{"turnId", pending_.value("turnId")}, {"additional", 20}};
        const bool changed = accepted ? request("continueModelCalls", params).toBool()
                                      : request("interrupt", {{"turnId", pending_.value("turnId")}}).toBool();
        if (changed) {
            showReview({});
            statusBar()->showMessage(accepted ? QStringLiteral("已为本轮增加 20 次模型调用，任务继续运行。")
                                             : QStringLiteral("正在停止本轮任务…"), 8000);
            refreshPending();
        }
    } else if (pending_.value("name").toString() == "ask_user") {
        const QString answer = answerBox_->currentText().trimmed();
        if (answer.isEmpty()) { QMessageBox::information(this, "需要回答", "请输入回答或选择一个选项。"); return; }
        if (request("answerQuestion", {{"answer", answer}, {"turnId", pending_.value("turnId")}}).toBool()) showReview({});
    } else if (request("approve", {{"accepted", accepted}, {"turnId", pending_.value("turnId")}}).toBool()) {
        showReview({});
        refreshPending();
    }
}
void MainWindow::onEvent(const QString &name, const QJsonObject &data) {
    if (name == "jobUpdated" || name == "jobFinished") {
        if (data.value("sessionId").toString() == sessionId_) {
            const QString jobId = data.value("jobId").toString();
            bool found = false;
            for (int index = 0; index < jobs_.size(); ++index) {
                if (jobs_.at(index).toObject().value("jobId").toString() != jobId) continue;
                jobs_.replace(index, data);
                found = true;
                break;
            }
            if (!found && !jobId.isEmpty()) jobs_.prepend(data);
            if (renderTimer_ && !renderTimer_->isActive()) renderTimer_->start();
        }
        return;
    }
    if (name == "turnStarted" || name == "turnCompleted" || name == "workflowRoute"
        || name == "itemStarted" || name == "itemDelta" || name == "itemCompleted") {
        handleTaskEvent(name, data);
        if (name == "turnStarted" || name == "turnCompleted") queueRefresh();
        return;
    }
    if (name == "status" && (data.value("sessionId").toString().isEmpty()
                              || data.value("sessionId").toString() == sessionId_)) {
        if (running_) modelCallCount_->setToolTip(data.value("text").toString().toHtmlEscaped());
        else statusBar()->showMessage(data.value("text").toString(),5000);
    }
    else if (name == "providerTest") {
        const QString message = data.value("message").toString();
        statusBar()->showMessage(message, 20000);
        QTimer::singleShot(0, this, [this]() { refreshKeyStatus(); });
    }
    else if (name == "approval" || name == "question") {
        if (data.value("sessionId").toString().isEmpty() || data.value("sessionId").toString() == sessionId_) {
            if (data.value("name").toString() == "model_budget") {
                updateModelCallCount({{"pending", data}});
                statusBar()->showMessage(QStringLiteral("本轮模型调用达到检查点，任务已暂停；请选择继续或停止。"));
            }
            showReview(data);
        }
        queueRefresh();
    }
    else if (name == "finished") {
        const QString finishedSessionId = data.value("sessionId").toString();
        approvalDrafts_.insert(finishedSessionId, 0);
        if (sessionId_ == finishedSessionId) {
            running_ = false; activeSessionId_.clear(); activeTurnId_.clear(); autoApproveTurn_ = false;
            sessionAutoApprove_ = request("sessionAutoApprove", {{"sessionId", sessionId_}}).toBool();
            sessionFullAutoApprove_ = request("sessionFullAutoApprove", {{"sessionId", sessionId_}}).toBool();
            const QSignalBlocker blocker(approvalMode_);
            approvalMode_->setCurrentIndex(sessionFullAutoApprove_ ? 3 : sessionAutoApprove_ ? 2 : 0);
            updateRunControls(); showReview({});
            statusBar()->showMessage(data.value("reason").toString());
        }
        queueRefresh();
    } else if (name == "changed") queueRefresh();
}
