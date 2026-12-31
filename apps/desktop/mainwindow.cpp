#include "mainwindow.hpp"
#include "theme.hpp"
#include "workflow_editor.hpp"
#include "workflow_designer.hpp"
#include "capability_dialog.hpp"

#include <QActionGroup>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDesktopServices>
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
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextOption>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>

namespace {
class SafeChatBrowser final : public QTextBrowser {
public:
    using QTextBrowser::QTextBrowser;
protected:
    QVariant loadResource(int, const QUrl &) override { return {}; }
};
class AttachmentComposer final : public QPlainTextEdit {
public:
    using QPlainTextEdit::QPlainTextEdit;
    std::function<void(const QString &)> onFile;
    std::function<void(const QByteArray &)> onImage;
protected:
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
QString html(const QString &value) { return value.toHtmlEscaped().replace("\n", "<br>"); }
QString markdownText(const QString &value) {
    QTextDocument document;
    QTextDocument::MarkdownFeatures features(QTextDocument::MarkdownDialectGitHub);
    features |= QTextDocument::MarkdownNoHTML;
    document.setMarkdown(value, features);
    const QString rendered = document.toHtml();
    const int body = rendered.indexOf("<body");
    if (body < 0) return html(value);
    const int start = rendered.indexOf('>', body);
    const int end = rendered.lastIndexOf("</body>");
    return start >= 0 && end > start ? rendered.mid(start + 1, end - start - 1) : html(value);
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

    auto *left = new QWidget(split); left->setObjectName("sidebar");
    auto *leftLayout = new QVBoxLayout(left); leftLayout->setContentsMargins(14, 14, 14, 12); leftLayout->setSpacing(10);
    auto *brand = new QLabel("◆  编程工作台", left); brand->setStyleSheet("font-size:17px;font-weight:700;");
    leftLayout->addWidget(brand);
    auto *sessionButton = new QPushButton("＋  新对话", left); sessionButton->setObjectName("primaryButton");
    leftLayout->addWidget(sessionButton);
    auto *projectRow = new QHBoxLayout;
    auto *projectLabel = new QLabel("项目", left); projectLabel->setObjectName("projectLabel");
    projectLabel->setStyleSheet("font-weight:600;");
    projectRow->addWidget(projectLabel); projectRow->addStretch();
    auto *openButton = new QPushButton("＋ 添加", left); projectRow->addWidget(openButton);
    leftLayout->addLayout(projectRow);
    auto *tabs = new QTabWidget(left);
    navigation_ = new QTreeWidget(tabs); navigation_->setObjectName("navigation");
    navigation_->setHeaderHidden(true); navigation_->setIndentation(17);
    files_ = new QListWidget(tabs); schedules_ = new QListWidget(tabs);
    tabs->addTab(navigation_, "项目"); tabs->addTab(files_, "文件"); tabs->addTab(schedules_, "定时");
    leftLayout->addWidget(tabs, 1);
    auto *scheduleButton = new QPushButton("＋  定时任务", left); leftLayout->addWidget(scheduleButton);
    split->addWidget(left);

    auto *middle = new QWidget(split); middle->setObjectName("content");
    auto *middleLayout = new QVBoxLayout(middle); middleLayout->setContentsMargins(22, 15, 22, 16); middleLayout->setSpacing(10);
    auto *header = new QHBoxLayout;
    conversationTitle_ = new QLabel("新对话", middle);
    conversationTitle_->setTextFormat(Qt::PlainText);
    conversationTitle_->setStyleSheet("font-size:17px;font-weight:650;");
    conversationTitle_->setMinimumWidth(140); conversationTitle_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    header->addWidget(conversationTitle_, 1);
    providerCombo_ = new QComboBox(middle); providerCombo_->setMinimumWidth(190); providerCombo_->setMaximumWidth(290);
    header->addWidget(providerCombo_);
    auto *workflowButton = new QPushButton(QStringLiteral("工作流"), middle);
    workflowButton->setObjectName("workflowButton");
    workflowButton->setToolTip("编辑工作流节点、连线和模型判断条件。保存后用于所有项目的新回合。");
    header->addWidget(workflowButton);
    auto *resourcesButton = new QPushButton(QStringLiteral("能力中心"), middle);
    resourcesButton->setObjectName("resourceCenterButton");
    resourcesButton->setToolTip(QStringLiteral("管理模型、智能体、知识库、向量库、MCP、Skills 和工具"));
    header->addWidget(resourcesButton);
    auto *settingsButton = new QToolButton(middle); settingsButton->setText("设置  ⋯");
    settingsButton->setPopupMode(QToolButton::InstantPopup);
    auto *settingsMenu = new QMenu(settingsButton);
    auto *newProviderAction = settingsMenu->addAction("新增模型连接");
    auto *providerAction = settingsMenu->addAction("模型连接设置");
    auto *testAction = settingsMenu->addAction("测试当前连接");
    settingsMenu->addSeparator();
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
    settingsButton->setMenu(settingsMenu); header->addWidget(settingsButton);
    middleLayout->addLayout(header);
    auto *subHeader = new QHBoxLayout;
    keyStatus_ = new QLabel("密钥：—", middle); keyStatus_->setObjectName("keyStatus");
    taskCount_ = new QLabel("运行中 0", middle); taskCount_->setObjectName("taskCount");
    modelCallCount_ = new QLabel(middle); modelCallCount_->setObjectName("modelCallCount");
    usage_ = new QLabel("用量：—", middle); usage_->setObjectName("usage");
    subHeader->addWidget(keyStatus_); subHeader->addSpacing(16); subHeader->addWidget(taskCount_);
    subHeader->addSpacing(16); subHeader->addWidget(modelCallCount_);
    subHeader->addStretch(); subHeader->addWidget(usage_);
    middleLayout->addLayout(subHeader);

    chat_ = new SafeChatBrowser(middle); chat_->setObjectName("chatView");
    chat_->setOpenLinks(false); chat_->setOpenExternalLinks(false);
    chat_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    middleLayout->addWidget(chat_, 1);

    reviewPanel_ = new QWidget(middle); reviewPanel_->setObjectName("reviewPanel");
    auto *reviewLayout = new QVBoxLayout(reviewPanel_); reviewLayout->setContentsMargins(14, 12, 14, 12); reviewLayout->setSpacing(8);
    reviewTitle_ = new QLabel("等待确认", reviewPanel_); reviewTitle_->setObjectName("reviewTitle");
    reviewTitle_->setTextFormat(Qt::PlainText);
    reviewTitle_->setStyleSheet("font-size:14px;font-weight:650;");
    reviewLayout->addWidget(reviewTitle_);
    review_ = new QPlainTextEdit(reviewPanel_); review_->setObjectName("reviewDetails");
    review_->setReadOnly(true); review_->setMaximumHeight(230);
    QFont mono("Cascadia Code"); mono.setStyleHint(QFont::Monospace); mono.setPointSize(10); review_->setFont(mono);
    reviewLayout->addWidget(review_);
    answerBox_ = new QComboBox(reviewPanel_); answerBox_->setEditable(true); answerBox_->setInsertPolicy(QComboBox::NoInsert);
    answerBox_->setPlaceholderText("输入回答或选择选项"); answerBox_->hide(); reviewLayout->addWidget(answerBox_);
    approvalScopeHint_ = new QLabel("批准一次只执行当前操作；自动批准只覆盖授权范围内的后续操作。", reviewPanel_);
    approvalScopeHint_->setObjectName("approvalScopeHint");
    approvalScopeHint_->setWordWrap(true); approvalScopeHint_->setStyleSheet("font-size:12px;");
    reviewLayout->addWidget(approvalScopeHint_);
    auto *reviewActions = new QHBoxLayout; reviewActions->addStretch();
    rejectButton_ = new QPushButton("拒绝", reviewPanel_);
    approveButton_ = new QPushButton("批准一次", reviewPanel_);
    approveTurnButton_ = new QPushButton("本次回答自动批准", reviewPanel_);
    approveTurnButton_->setObjectName("approveTurnButton");
    approveSessionButton_ = new QPushButton("本会话自动批准", reviewPanel_);
    approveSessionButton_->setObjectName("approveSessionButton");
    approveSessionButton_->setProperty("primary", true);
    approveAllSessionButton_ = new QPushButton("本会话后续免审批", reviewPanel_);
    approveAllSessionButton_->setObjectName("approveAllSessionButton");
    reviewActions->addWidget(rejectButton_); reviewActions->addWidget(approveButton_);
    reviewActions->addWidget(approveTurnButton_); reviewActions->addWidget(approveSessionButton_);
    reviewActions->addWidget(approveAllSessionButton_);
    reviewLayout->addLayout(reviewActions); middleLayout->addWidget(reviewPanel_);

    auto *composerCard = new QWidget(middle); composerCard->setObjectName("composerCard");
    auto *composerLayout = new QVBoxLayout(composerCard); composerLayout->setContentsMargins(12, 10, 12, 10); composerLayout->setSpacing(7);
    attachmentStrip_ = new QWidget(composerCard); attachmentStrip_->setObjectName("attachmentStrip");
    attachmentStrip_->setVisible(false); composerLayout->addWidget(attachmentStrip_);
    attachmentWarning_ = new QLabel(composerCard);
    attachmentWarning_->setObjectName("attachmentWarning");
    attachmentWarning_->setVisible(false); composerLayout->addWidget(attachmentWarning_);
    auto *attachmentComposer = new AttachmentComposer(composerCard);
    attachmentComposer->onFile = [this](const QString &path) { stageFile(path); };
    attachmentComposer->onImage = [this](const QByteArray &bytes) { stageImage(bytes); };
    composer_ = attachmentComposer; composer_->setObjectName("composer");
    composer_->setPlaceholderText("描述任务，或继续当前对话…");
    composer_->setFixedHeight(74); composer_->setFrameShape(QFrame::NoFrame);
    composer_->setStyleSheet("background:transparent;border:0;padding:3px;font-size:15px;");
    composerLayout->addWidget(composer_);
    auto *composerActions = new QHBoxLayout;
    attachButton_ = new QPushButton("＋ 附件", composerCard);
    attachButton_->setObjectName("attachButton"); composerActions->addWidget(attachButton_);
    screenshotButton_ = new QPushButton("截图", composerCard);
    screenshotButton_->setObjectName("screenshotButton"); composerActions->addWidget(screenshotButton_);
    approvalMode_ = new QComboBox(composerCard);
    approvalMode_->setObjectName("approvalMode");
    approvalMode_->addItem("按风险审批", 0);
    approvalMode_->addItem("本次回答自动批准", 1);
    approvalMode_->addItem("本会话自动批准", 2);
    approvalMode_->addItem("本会话全部免审批", 3);
    approvalMode_->setToolTip("相同命令按程序名匹配，与参数无关。本会话全部免审批覆盖一般命令、项目外访问、删除移动和并行冲突；涉及系统或软件关键文件的破坏性操作仍需三次确认，模型提问仍需回答。选按风险审批可关闭会话授权。");
    composerActions->addWidget(approvalMode_);
    composerHint_ = new QLabel(composerCard);
    composerHint_->setObjectName("composerHint"); composerHint_->setStyleSheet("font-size:13px;");
    composerHint_->setTextFormat(Qt::PlainText);
    composerHint_->setMinimumWidth(0); composerHint_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    composerHint_->setToolTip("发送后沿工作流连线运行，遇到分支时由模型根据上下文判断。高风险操作仍按审批设置处理。");
    composerActions->addWidget(composerHint_,1);
    cancelButton_ = new QPushButton("停止", composerCard); cancelButton_->setObjectName("cancelButton"); composerActions->addWidget(cancelButton_);
    sendButton_ = new QPushButton("发送", composerCard); sendButton_->setObjectName("sendButton"); composerActions->addWidget(sendButton_);
    composerLayout->addLayout(composerActions); middleLayout->addWidget(composerCard);

    split->addWidget(middle); split->setSizes({270, 1050}); left->setMinimumWidth(220); middle->setMinimumWidth(540);
    setCentralWidget(root); statusBar()->showMessage("就绪"); showReview({});

    connect(openButton, &QPushButton::clicked, this, [this]() { addProject(); });
    connect(sessionButton, &QPushButton::clicked, this, [this]() { addSession(); });
    connect(scheduleButton, &QPushButton::clicked, this, [this]() { addSchedule(); });
    connect(newProviderAction, &QAction::triggered, this, [this]() { configureProvider(true); });
    connect(providerAction, &QAction::triggered, this, [this]() { configureProvider(false); });
    connect(testAction, &QAction::triggered, this, [this]() { testSelectedProvider(); });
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
    connect(resourcesButton, &QPushButton::clicked, this, [this]() {
        auto *dialog = new CapabilityDialog(backend_, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
        connect(dialog, &QDialog::finished, this, [this]() { refreshProviders(); });
    });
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
    auto *shortcut = new QShortcut(QKeySequence("Ctrl+Return"), this);
    connect(shortcut, &QShortcut::activated, this, [this]() { sendMessage(); });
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
        const QString title = item->parent() ? item->data(0, Qt::UserRole + 2).toString() : QStringLiteral("新对话");
        conversationTitle_->setText(title.size() > 70 ? title.left(68) + QStringLiteral("…") : title);
        conversationTitle_->setToolTip(title);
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
        QTextBrowser#chatView { background:@WINDOW@; color:@TEXT@; border:0; padding:20px 36px; font-size:15px; selection-background-color:@SELECTED@; selection-color:#ffffff; }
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
        QToolTip { background:@SURFACE@; color:@TEXT@; border:1px solid @BORDER@; padding:5px; }
        QLabel#projectLabel,QLabel#keyStatus,QLabel#usage,QLabel#taskCount,QLabel#composerHint { color:@MUTED@; }
        QLabel#approvalScopeHint,QLabel#queuedStatus,QLabel#attachmentWarning { color:@NOTICE@; }
    )");
    const struct { const char *token; const char *darkValue; const char *lightValue; } colors[] = {
        {"@WINDOW@", "#171719", "#f7f8fa"}, {"@SIDEBAR@", "#1d1d20", "#edf0f4"},
        {"@SURFACE@", "#252529", "#ffffff"}, {"@FIELD@", "#242428", "#ffffff"},
        {"@TEXT@", "#eef0f3", "#20242b"}, {"@MUTED@", "#b5bbc5", "#526070"},
        {"@BORDER@", "#434650", "#c4cbd5"}, {"@BUTTON@", "#2d3036", "#e9edf3"},
        {"@HOVER@", "#393e49", "#dce5f1"}, {"@PRESSED@", "#46536a", "#cdd9e9"},
        {"@SELECTED@", "#4168aa", "#315b9d"}, {"@SELECTED_HOVER@", "#31568f", "#244c86"},
        {"@ACCENT@", "#a9c6fa", "#315b9d"}, {"@PRIMARY@", "#d7d9df", "#315b9d"},
        {"@PRIMARY_TEXT@", "#18181b", "#ffffff"}, {"@PRIMARY_HOVER@", "#ffffff", "#244c86"},
        {"@DISABLED_BG@", "#292b30", "#e8ebef"}, {"@DISABLED_TEXT@", "#aeb3bd", "#65707f"},
        {"@NOTICE@", "#dcc38d", "#765010"}
    };
    for (const auto &color : colors)
        css.replace(QLatin1StringView(color.token), QLatin1StringView(dark ? color.darkValue : color.lightValue));
    setStyleSheet(css);
    if (chat_) renderChat();
}

QJsonValue MainWindow::request(const QString &method, const QJsonObject &params) {
    const auto response = backend_.call(method, params);
    if (!response.value("ok").toBool()) { statusBar()->showMessage("错误：" + response.value("error").toString(), 10000); return {}; }
    return response.value("result");
}
void MainWindow::refresh() { refreshProjects(); refreshProviders(); refreshFiles(); refreshSchedules(); refreshMessages(); refreshEvents(); refreshPending(); refreshUsage(); refreshJobs(); }
void MainWindow::refreshProjects() {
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
        auto *group = new QTreeWidgetItem(navigation_, {QStringLiteral("▣  ") + projectName
            + (projectRunning ? QStringLiteral("  · %1").arg(projectRunning) : QString())});
        group->setData(0, Qt::UserRole, projectId);
        group->setData(0, Qt::UserRole + 2, projectName);
        group->setToolTip(0, project.value("path").toString()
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
            auto *conversation = new QTreeWidgetItem(group,
                {(task.isEmpty() ? QString() : pendingName.isEmpty() ? QStringLiteral("● ") : QStringLiteral("◆ ")) + title});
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
    projectId_ = selected ? selected->data(0, Qt::UserRole).toString() : QString();
    sessionId_ = selected && selected->parent() ? selected->data(0, Qt::UserRole + 1).toString() : QString();
    switchComposerDraft();
    const QString title = selected && selected->parent() ? selected->data(0, Qt::UserRole + 2).toString() : QStringLiteral("新对话");
    conversationTitle_->setText(title.size() > 70 ? title.left(68) + QStringLiteral("…") : title);
    conversationTitle_->setToolTip(title);
}
void MainWindow::refreshProviders() {
    QString selected = providerCombo_->currentData().toString();
    if (selected.isEmpty()) selected = QSettings().value("last_provider_id").toString();
    const QSignalBlocker blocker(providerCombo_); providerCombo_->clear();
    providerProfiles_.clear();
    int firstConfigured = -1;
    for (const auto &v : request("providers").toArray()) {
        const auto p = v.toObject();
        providerProfiles_.insert(p.value("id").toString(), p);
        if (!p.value("enabled").toBool(true)) continue;
        const QJsonArray modalities = p.value("modalities").toArray();
        const QString capability = modalities.contains("video") ? " · 视频" : modalities.contains("image") ? " · 图文" : " · 文本";
        providerCombo_->addItem(p.value("name").toString() + " · " + p.value("model").toString() + capability,
                                p.value("id").toString());
        if (firstConfigured < 0 && !p.value("model").toString().isEmpty()) firstConfigured = providerCombo_->count() - 1;
    }
    int index = providerCombo_->findData(selected); if (index < 0) index = firstConfigured;
    if (index < 0 && providerCombo_->count() > 0) index = 0;
    providerCombo_->setCurrentIndex(index);
    refreshKeyStatus();
    renderAttachmentStrip();
}
void MainWindow::refreshKeyStatus() {
    const QString id = providerCombo_->currentData().toString();
    if (id.isEmpty()) { keyStatus_->setText("密钥：—"); return; }
    const QString source = request("keySource", {{"providerId", id}}).toString();
    const QString label = source == "saved" ? "已存系统凭据库" : source == "session" ? "本次运行有效"
                        : source == "environment" ? "环境变量" : source == "local" ? "本地连接" : "未设置";
    keyStatus_->setText("密钥：" + label);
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
    auto *scroll = chat_->verticalScrollBar();
    const bool nearBottom = !preserveScrollOnce_ && scroll->value() >= scroll->maximum() - 35;
    const int previous = scroll->value();
    preserveScrollOnce_ = false;
    const bool dark = ThemeManager::instance().dark();
    const auto themed = [dark](QString fragment) {
        if (dark) return fragment;
        const struct { const char *before; const char *after; } colors[] = {
            {"#171719", "#f7f8fa"}, {"#e8e8ea", "#20242b"},
            {"#dddde0", "#20242b"}, {"#a9a9af", "#526070"},
            {"#303035", "#e7ebf1"}, {"#f0f0f1", "#20242b"},
            {"#dddde1", "#303842"}, {"#b2b2ba", "#526070"},
            {"#b9bac2", "#245a9f"}, {"#222226", "#edf0f4"},
            {"#9b9ca5", "#526070"}, {"#b9bac4", "#245a9f"},
            {"#9daed4", "#225ba9"}, {"#ededf0", "#20242b"},
            {"#9d9ea7", "#245a9f"}, {"#e8e8eb", "#20242b"},
            {"#a0a0a8", "#526070"}, {"#b8a788", "#79530e"}
        };
        for (const auto &color : colors)
            fragment.replace(QLatin1StringView(color.before), QLatin1StringView(color.after));
        return fragment;
    };
    QString body = themed("<html><body style='background:#171719;color:#e8e8ea;font-family:Microsoft YaHei UI,Noto Sans CJK SC;font-size:15px;'>");
    if (messages_.isEmpty()) {
        body += themed("<div style='margin:70px 15%;font-size:18px;color:#dddde0;'>开始一个新对话</div>"
                       "<div style='margin:0 15%;color:#a9a9af;'>描述编程、电脑操作或知识问答任务。发送后点击本轮「工作流」查看模型选择的路径和调用记录。</div>");
    }
    struct MessageTurn {
        QJsonObject user;
        QVector<QJsonObject> steers;
        QVector<QJsonObject> assistants;
        QVector<QJsonObject> tools;
        QVector<QJsonObject> notices;
    };
    QVector<MessageTurn> messageTurns;
    for (const auto &value : messages_) {
        const QJsonObject message = value.toObject();
        const QString role = message.value("role").toString();
        if (role == "user" && (!message.value("meta").toObject().value("steer").toBool() || messageTurns.isEmpty())) {
            messageTurns.push_back({message, {}, {}, {}, {}});
            continue;
        }
        if (messageTurns.isEmpty()) messageTurns.push_back({});
        auto &turn = messageTurns.last();
        if (role == "user") turn.steers.push_back(message);
        else if (role == "assistant") turn.assistants.push_back(message);
        else if (role == "tool") turn.tools.push_back(message);
        else if (role == "notice") turn.notices.push_back(message);
    }
    QVector<int> eventTurnForMessage(messageTurns.size(), -1);
    int candidate = messageTurns.size() - 1;
    for (int i = turns_.size() - 1; i >= 0 && candidate >= 0; --i) {
        const QString prompt = turns_[i].prompt;
        if (!prompt.isEmpty()) {
            while (candidate >= 0 && messageTurns[candidate].user.value("content").toString() != prompt) --candidate;
        }
        if (candidate >= 0) eventTurnForMessage[candidate--] = i;
    }
    for (int index = 0; index < messageTurns.size(); ++index) {
        const auto &turn = messageTurns[index];
        const TurnDisplay *eventTurn = eventTurnForMessage[index] >= 0 ? &turns_[eventTurnForMessage[index]] : nullptr;
        const bool active = eventTurn && running_ && sessionId_ == activeSessionId_ && eventTurn->id == activeTurnId_;
        const QString userContent = turn.user.value("content").toString();
        if (!userContent.isEmpty()) {
            body += themed("<table width='100%' cellspacing='0' cellpadding='0' style='margin-top:20px;'><tr><td width='38%'></td>"
                           "<td width='62%' bgcolor='#303035' style='padding:12px 16px;color:#f0f0f1;'>")
                    + markdownText(userContent.left(16000)) + "</td></tr></table>";
        }
        const QJsonArray userAttachments = turn.user.value("meta").toObject().value("attachments").toArray();
        if (!userAttachments.isEmpty()) {
            body += themed("<div style='margin:5px 0 10px 38%;color:#aeb2bd;'>附件：");
            for (const QJsonValue &value : userAttachments) {
                const QJsonObject item = value.toObject();
                body += "<span style='display:inline-block;margin:2px 6px 2px 0;padding:5px 9px;border:1px solid #555b68;border-radius:7px;'>"
                    + html(item.value("name").toString()) + "</span>";
            }
            body += "</div>";
        }
        for (const QJsonObject &steer : turn.steers)
            body += themed("<div style='margin:8px 0 8px 38%;padding:9px 14px;background:#303035;color:#dddde1;'>")
                    + markdownText(steer.value("content").toString().left(8000)) + "</div>";

        QStringList processItems;
        QString latest;
        int readCount = 0, commandCount = 0, editCount = 0, otherCount = 0;
        QString partial;
        if (eventTurn) {
            QString lastAssistantId;
            for (const QString &itemId : eventTurn->itemIds)
                if (activityDetails_.value(itemId).value("type").toString() == "assistant") lastAssistantId = itemId;
            for (const QString &itemId : eventTurn->itemIds) {
                const QJsonObject detail = activityDetails_.value(itemId);
                const QJsonObject data = detail.value("data").toObject();
                const QString type = detail.value("type").toString();
                if (type == "assistant") {
                    if (itemId == lastAssistantId && active && data.value("status").toString().isEmpty()) {
                        const auto kind = data.value("nodeType").toString();
                        if (kind == "condition") latest = "正在判断分支";
                        else if (kind == "loop") latest = "正在判断是否继续循环";
                        else {
                            partial = activityTexts_.value(itemId);
                            latest = partial.isEmpty() ? "正在请求模型" : "正在生成回复";
                        }
                        const auto name = data.value("agentName").toString();
                        if (!name.isEmpty()) latest = oneLine(name,20) + " · " + latest;
                    }
                    if (data.value("toolCalls").toArray().isEmpty()) continue;
                    ++otherCount;
                } else if (type == "tool" || type == "fileChange") {
                    const QString name = data.value("name").toString();
                    if (name == "read_file" || name == "search_code" || name == "list_files") ++readCount;
                    else if (name == "run_command") ++commandCount;
                    else if (name == "write_file" || name == "apply_patch" || type == "fileChange") ++editCount;
                    else ++otherCount;
                } else if (type == "question") ++otherCount;
                else continue;
                latest = type == "assistant" ? QStringLiteral("已生成中间回复") : toolLabel(data);
                const QString status = data.value("status").toString();
                const QString mark = status == "failed" ? QStringLiteral("⚠ ") : status.isEmpty() ? QStringLiteral("◌ ") : QStringLiteral("✓ ");
                processItems.push_back(themed("<div style='margin:5px 0 5px 16px;color:#b2b2ba;'>") + mark
                                       + themed("<a style='color:#b9bac2;text-decoration:none;' href='workbench://item/")
                                       + QString::fromLatin1(QUrl::toPercentEncoding(itemId)) + "'>"
                                       + html(latest) + "</a></div>");
            }
            for (const QJsonObject &assistant : turn.assistants) {
                if (!assistant.value("meta").toObject().value("workflow_internal").toBool()) continue;
                const QString content = assistant.value("content").toString();
                if (content.trimmed().isEmpty()) continue;
                ++otherCount;
                processItems.push_back(themed(QStringLiteral("<div style='margin:7px 0 7px 16px;color:#b2b2ba;'>智能体交接 · "))
                                       + markdownText(content.left(1800)) + "</div>");
            }
        } else {
            for (int i = 0; i + 1 < turn.assistants.size(); ++i) {
                const QString content = turn.assistants[i].value("content").toString();
                if (!content.trimmed().isEmpty()) {
                    ++otherCount;
                    processItems.push_back(themed("<div style='margin:7px 0 7px 16px;color:#b2b2ba;'>")
                                           + markdownText(content.left(4000)) + "</div>");
                }
            }
            for (const QJsonObject &tool : turn.tools) {
                ++otherCount;
                const QString name = tool.value("meta").toObject().value("name").toString("工具");
                processItems.push_back(themed("<div style='margin:5px 0 5px 16px;color:#b2b2ba;'>⚙ ") + html(name)
                                       + " · " + html(oneLine(safeOutput(tool.value("content").toString()), 150)) + "</div>");
            }
        }
        if (eventTurn && active && latest.isEmpty())
            latest = partial.isEmpty() ? QStringLiteral("正在请求模型") : QStringLiteral("正在生成回复");
        const bool hasDecisions = eventTurn && !eventTurn->decisions.isEmpty();
        const bool hasProcess = !processItems.isEmpty() || active || eventTurn;
        if (hasProcess) {
            QString summary;
            if (active) summary = "正在处理";
            else summary = "查看本轮过程";
            QStringList counts;
            if (hasDecisions) counts << QStringLiteral("分支判断 %1 次").arg(eventTurn->decisions.size());
            if (readCount) counts << QStringLiteral("读取/搜索 %1 次").arg(readCount);
            if (commandCount) counts << QStringLiteral("运行 %1 条命令").arg(commandCount);
            if (editCount) counts << QStringLiteral("编辑 %1 个文件").arg(editCount);
            if (otherCount) counts << QStringLiteral("其他 %1 项").arg(otherCount);
            if (active && !latest.isEmpty()) counts << latest;
            if (!counts.isEmpty()) summary += " · " + counts.join(" · ");
            const QString toggleId = eventTurn ? eventTurn->id : sessionId_ + "-message-" + QString::number(index);
            const bool expanded = expandedTurns_.contains(toggleId);
            body += themed("<div style='margin:16px 13% 8px 2px;padding:8px 11px;color:#9b9ca5;background:#222226;'>");
            if (!processItems.isEmpty() || active || hasDecisions)
                body += themed("<a style='color:#b9bac4;text-decoration:none;' href='workbench://turn/")
                    + QString::fromLatin1(QUrl::toPercentEncoding(toggleId)) + "'>"
                    + html(summary) + (expanded ? QStringLiteral("  ▴") : QStringLiteral("  ▾")) + "</a>";
            if (eventTurn)
                body += themed(" &nbsp; <a style='color:#9daed4;text-decoration:none;' href='workbench://flow/")
                        + QString::fromLatin1(QUrl::toPercentEncoding(eventTurn->id)) + "'>工作流"
                        + (eventTurn->routeName.isEmpty() ? QString() : " · "+html(oneLine(eventTurn->routeName,24)))+" ↗</a>";
            if (expanded && hasDecisions)
                for (const auto &decision : eventTurn->decisions)
                    body += themed("<div style='margin:5px 0 5px 16px;color:#b2b2ba;'>") + html(decision) + "</div>";
            if (expanded) for (const QString &row : processItems) body += row;
            body += "</div>";
        }
        QJsonObject finalAssistant;
        for (int i = turn.assistants.size() - 1; i >= 0; --i) {
            const QJsonObject candidate = turn.assistants[i];
            if (!candidate.value("meta").toObject().value("workflow_internal").toBool()
                && candidate.value("meta").toObject().value("tool_calls").toArray().isEmpty()
                && !candidate.value("content").toString().trimmed().isEmpty()) {
                finalAssistant = turn.assistants[i]; break;
            }
        }
        const QString finalText = finalAssistant.value("content").toString();
        if (!finalText.isEmpty()) {
            body += themed("<div style='margin:20px 12% 22px 2px;padding:3px 2px;color:#ededf0;'>")
                    + markdownText(finalText.left(50000));
            const QString messageId = finalAssistant.value("id").isString()
                ? finalAssistant.value("id").toString() : QString::number(finalAssistant.value("id").toInteger());
            if (!messageId.isEmpty() && messageId != "0")
                body += themed("<div style='margin-top:10px;font-size:12px;'><a style='color:#9d9ea7;text-decoration:none;' href='workbench://branch/")
                        + QString::fromLatin1(QUrl::toPercentEncoding(messageId)) + "'>分支到新聊天 ↗</a></div>";
            body += "</div>";
        } else if (active && !partial.isEmpty()) {
            body += themed("<div style='margin:19px 12% 20px 2px;color:#e8e8eb;'>"
                           "<span style='color:#a0a0a8;font-size:12px;'>正在生成</span>")
                    + markdownText(partial.right(30000)) + "</div>";
        }
        if (eventTurn) for (const QJsonValue &value : jobs_) {
            const QJsonObject job = value.toObject();
            if (job.value("turnId").toString() != eventTurn->id) continue;
            const QString jobId = job.value("jobId").toString();
            if (jobId.isEmpty()) continue;
            const QString state = job.value("status").toString();
            const QString stateText = state == "running" || state == "starting" ? QStringLiteral("运行中")
                : state == "completed" ? QStringLiteral("已完成")
                : state == "cancelled" ? QStringLiteral("已取消")
                : state == "timed_out" ? QStringLiteral("已超时")
                : state == "interrupted" ? QStringLiteral("已中断") : QStringLiteral("失败");
            const QString percent = job.value("percent").isDouble()
                ? QStringLiteral(" · %1%").arg(qRound(job.value("percent").toDouble())) : QString();
            const QProcess *viewer = jobViewers_.value(jobId, nullptr);
            const bool visible = viewer && viewer->state() != QProcess::NotRunning;
            body += themed("<div style='margin:8px 12% 8px 2px;padding:9px 12px;background:#222226;color:#dddde0;'>")
                + html(job.value("title").toString()) + QStringLiteral(" · ") + stateText + percent
                + themed(" &nbsp; <a style='color:#9daed4;text-decoration:none;' href='workbench://job/")
                + QString::fromLatin1(QUrl::toPercentEncoding(jobId)) + "'>"
                + (visible ? QStringLiteral("隐藏进度") : QStringLiteral("显示进度")) + " ↗</a></div>";
        }
        if (finalText.isEmpty()) {
            const bool hasTurnReason = eventTurn && !active
                && (eventTurn->status == "failed" || eventTurn->status == "interrupted")
                && !eventTurn->reason.trimmed().isEmpty();
            if (hasTurnReason)
                body += themed("<div style='margin:10px 12% 10px 2px;color:#b8a788;'>")
                        + html(eventTurn->status == "failed" ? QStringLiteral("任务失败：") : QStringLiteral("任务已中断："))
                        + html(eventTurn->reason) + "</div>";
            QSet<QString> displayedNotices;
            for (const QJsonObject &notice : turn.notices) {
                const QString content = notice.value("content").toString().trimmed();
                if (content.isEmpty() || displayedNotices.contains(content)
                    || (hasTurnReason && content == eventTurn->reason.trimmed())) continue;
                displayedNotices.insert(content);
                body += themed("<div style='margin:10px 12% 10px 2px;color:#b8a788;'>")
                        + markdownText(content.left(2000)) + "</div>";
            }
        }
    }
    body += "</body></html>";
    chat_->setHtml(body);
    scroll->setValue(nearBottom ? scroll->maximum() : qMin(previous, scroll->maximum()));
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
                          record.value("reason").toString(), {}});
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
    const QString itemId = data.value("itemId").toString();
    if (itemId.isEmpty()) return;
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
    sendButton_->setEnabled(true);
    sendButton_->setText(canSteer ? "补充" : "发送");
    cancelButton_->setEnabled(canSteer);
    approvalMode_->setEnabled(!projectId_.isEmpty());
    sendButton_->setToolTip(canSteer ? QStringLiteral("立即补充当前任务；下一次模型请求将看到这条指示") : QString());
    cancelButton_->setToolTip(canSteer ? QStringLiteral("停止当前会话的任务") : QString());
    composer_->setPlaceholderText(canSteer ? "输入要立即加入当前任务的补充或纠正…" : "描述任务，或提出问题…");
    composerHint_->setText(canSteer ? "沿用本轮工作流" : "Ctrl+Enter 发送 · 由模型判断分支");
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
    if (sessionId_.isEmpty()) { usage_->setText("用量：—"); return; }
    const auto u = request("usage", {{"sessionId", sessionId_}}).toObject();
    usage_->setText(QString("输入 %1 · 输出 %2 token%3").arg(u.value("input").toInteger()).arg(u.value("output").toInteger()).arg(u.value("complete").toBool() ? "" : " · 部分未知"));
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
    if (!active) { answerBox_->clear(); return; }
    review_->setMinimumHeight(question || modelBudget ? 65 : 130);
    review_->setMaximumHeight(question || modelBudget ? 125 : 230);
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
        const QString itemId = pending.value("itemId").toString();
        if (!itemId.isEmpty()) {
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
        review_->setPlainText(riskLine + agentLine + QStringLiteral("操作：%1\n解释器：%2\n工作目录：%3\n最长运行：%4 秒\n\n即将执行的完整命令：\n%5")
                                  .arg(background ? QStringLiteral("启动独立于当前对话轮次的后台任务")
                                                  : QStringLiteral("运行命令"))
                                  .arg(shell.isEmpty() ? QStringLiteral("系统默认") : shell,
                                       pending.value("target").toString())
                                  .arg(pending.value("timeoutMs").toInt(120000) / 1000)
                                  .arg(pending.value("command").toString()));
    } else {
        reviewTitle_->setText(QStringLiteral("待确认操作 · ") + name);
        review_->setPlainText(riskLine + agentLine + QStringLiteral("操作类型：%1\n目标：%2")
                                  .arg(name, pending.value("target").toString()));
    }
    if (!question && !modelBudget && !conflict) {
        const QString serverHint = pending.value("approvalScopeHint").toString().trimmed();
        QString scope = critical
            ? QStringLiteral("此命令需连续确认三次；自动批准与同程序授权均不能跳过。任一步拒绝即取消命令。")
            : exactCommandScope
            ? QStringLiteral("同程序授权只看可执行程序名，与参数无关；例如 python.exe -c 的脚本内容变化仍视为同程序。另可选择本会话全部免审批，关键文件破坏性操作仍需三次确认。")
            : explicitApproval
                ? QStringLiteral("此项为识别出的高风险操作；可批准一次或开启本会话全部免审批。系统或软件关键文件的破坏性命令仍须三次确认。")
                : QStringLiteral("批准一次仅执行上方操作；本次回答自动批准覆盖当前轮后续普通操作，结束即失效；本会话自动批准覆盖此会话后续普通操作，可在输入框关闭。识别出的高风险操作仍逐项确认；普通命令也可能有未识别的外部效果。");
        if (!serverHint.isEmpty()) scope = serverHint + "\n" + scope;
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
void MainWindow::addSession() {
    if (projectId_.isEmpty()) { addProject(); if (projectId_.isEmpty()) return; }
    const QString id = request("addSession", {{"projectId", projectId_}, {"title", "新对话"},
                                               {"providerId", providerCombo_->currentData().toString()}}).toString();
    if (id.isEmpty()) return;
    sessionId_ = id;
    refreshSessions(); refreshMessages(); refreshEvents(); refreshPending(); refreshUsage();
    composer_->setFocus();
}
void MainWindow::showNavigationMenu(const QPoint &position) {
    QTreeWidgetItem *item = navigation_->itemAt(position);
    if (!item) return;
    const QString projectId = item->data(0, Qt::UserRole).toString();
    const QString sessionId = item->data(0, Qt::UserRole + 1).toString();
    QMenu menu(this);
    if (sessionId.isEmpty()) {
        const QString name = item->data(0, Qt::UserRole + 2).toString();
        const QString path = item->toolTip(0);
        QAction *newChat = menu.addAction("新建会话");
        QAction *rename = menu.addAction("重命名项目");
        QAction *move = menu.addAction("更改项目目录");
        menu.addSeparator();
        QAction *remove = menu.addAction("删除项目记录…");
        QAction *selected = menu.exec(navigation_->viewport()->mapToGlobal(position));
        if (selected == newChat) { projectId_ = projectId; addSession(); }
        else if (selected == rename) renameProject(projectId, name);
        else if (selected == move) changeProjectPath(projectId, path);
        else if (selected == remove) deleteProject(projectId, name);
    } else {
        const QString title = item->data(0, Qt::UserRole + 2).toString();
        QAction *branch = menu.addAction("分支到新聊天");
        QAction *rename = menu.addAction("重命名会话");
        menu.addSeparator();
        QAction *remove = menu.addAction("删除会话…");
        QAction *selected = menu.exec(navigation_->viewport()->mapToGlobal(position));
        if (selected == branch) branchSession(sessionId);
        else if (selected == rename) renameSession(sessionId, title);
        else if (selected == remove) deleteSession(sessionId, title);
    }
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
void MainWindow::configureProvider(bool createNew) {
    QDialog dialog(this); dialog.setWindowTitle(createNew ? "新建模型连接" : "模型连接设置"); dialog.resize(670, 570);
    auto *layout = new QVBoxLayout(&dialog); auto *form = new QFormLayout;
    auto *name = new QLineEdit(&dialog), *url = new QLineEdit(&dialog), *model = new QLineEdit(&dialog), *keyEnv = new QLineEdit(&dialog), *key = new QLineEdit(&dialog);
    auto *credentialRef = new QLineEdit(&dialog);
    auto *platform = new QComboBox(&dialog);
    platform->addItem("智增增聚合平台", "zhizengzeng");
    platform->addItem("其他聚合平台", "aggregator");
    platform->addItem("模型厂商直连", "direct");
    platform->addItem("本地 Ollama", "ollama");
    auto *category = new QComboBox(&dialog);
    category->addItem("全部对话模型", "all"); category->addItem("文本", "text");
    category->addItem("图文", "image"); category->addItem("视频理解", "video");
    auto *catalog = new QComboBox(&dialog);
    const QJsonArray suggestions = request("modelCatalog").toArray();
    auto *imageInput = new QCheckBox("图片输入", &dialog);
    auto *videoInput = new QCheckBox("视频输入", &dialog);
    auto *modalityRow = new QWidget(&dialog);
    auto *modalityLayout = new QHBoxLayout(modalityRow); modalityLayout->setContentsMargins(0, 0, 0, 0);
    modalityLayout->addWidget(new QLabel("文本", modalityRow)); modalityLayout->addWidget(imageInput);
    modalityLayout->addWidget(videoInput); modalityLayout->addStretch();
    auto *kind = new QComboBox(&dialog); kind->addItems({"openai", "anthropic", "ollama"}); key->setEchoMode(QLineEdit::Password);
    QJsonObject existing;
    if (!createNew) {
        const QString selectedId = providerCombo_->currentData().toString();
        for (const auto &v : request("providers").toArray()) if (v.toObject().value("id").toString() == selectedId) existing = v.toObject();
    }
    name->setText(existing.value("name").toString()); url->setText(existing.value("url").toString()); model->setText(existing.value("model").toString()); keyEnv->setText(existing.value("keyEnv").toString());
    credentialRef->setText(existing.value("credentialRef").toString());
    QString platformId = existing.value("platformId").toString(createNew ? "zhizengzeng" : "aggregator");
    if (platformId == "custom") platformId = "aggregator";
    const int platformIndex = platform->findData(platformId);
    platform->setCurrentIndex(qMax(0, platformIndex));
    const QJsonArray savedModalities = existing.value("modalities").toArray();
    imageInput->setChecked(savedModalities.contains("image")); videoInput->setChecked(savedModalities.contains("video"));
    kind->setCurrentText(existing.value("kind").toString("openai"));
    const auto updatePlaceholder = [url](const QString &value) {
        url->setPlaceholderText(value == "anthropic" ? "https://api.anthropic.com" : value == "ollama" ? "http://127.0.0.1:11434" : "https://api.example.com/v1");
    };
    connect(kind, &QComboBox::currentTextChanged, &dialog, updatePlaceholder);
    updatePlaceholder(kind->currentText());
    const auto fillCatalog = [catalog, category, suggestions, model]() {
        const QString selected = model->text();
        catalog->clear(); catalog->addItem("从预置目录选择模型…", QJsonObject());
        for (const QJsonValue &value : suggestions) {
            const QJsonObject item = value.toObject();
            const QString filter = category->currentData().toString();
            if (filter != "all" && !item.value("modalities").toArray().contains(filter)) continue;
            const QString label = item.value("vendor").toString() + " · " + item.value("model").toString();
            catalog->addItem(label, item);
            if (item.value("model").toString() == selected) catalog->setCurrentIndex(catalog->count() - 1);
        }
    };
    connect(category, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, fillCatalog);
    connect(catalog, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [catalog, name, kind, url, model, credentialRef, imageInput, videoInput](int index) {
        const QJsonObject item = catalog->itemData(index).toJsonObject();
        if (item.isEmpty()) return;
        name->setText(item.value("vendor").toString() + " · " + item.value("model").toString());
        kind->setCurrentText(item.value("kind").toString());
        url->setText(item.value("url").toString()); model->setText(item.value("model").toString());
        credentialRef->setText(item.value("credentialRef").toString());
        const QJsonArray modalities = item.value("modalities").toArray();
        imageInput->setChecked(modalities.contains("image")); videoInput->setChecked(modalities.contains("video"));
    });
    connect(platform, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [platform, catalog, category, url, credentialRef, kind]() {
        const QString id = platform->currentData().toString();
        catalog->setEnabled(id == "zhizengzeng"); category->setEnabled(id == "zhizengzeng");
        if (id == "zhizengzeng") {
            if (url->text().isEmpty()) url->setText("https://api.zhizengzeng.com/v1");
            if (credentialRef->text().isEmpty()) credentialRef->setText("zhizengzeng:default");
        } else if (id == "ollama") {
            kind->setCurrentText("ollama");
            if (url->text().isEmpty()) url->setText("http://127.0.0.1:11434");
        }
    });
    fillCatalog();
    if (createNew) { url->setText("https://api.zhizengzeng.com/v1"); credentialRef->setText("zhizengzeng:default"); }
    form->addRow("平台", platform); form->addRow("模态筛选", category); form->addRow("预置模型", catalog);
    form->addRow("连接名称", name); form->addRow("协议", kind); form->addRow("API 基础地址", url); form->addRow("模型 ID", model);
    form->addRow("输入模态", modalityRow); form->addRow("共享密钥槽", credentialRef);
    form->addRow("密钥环境变量（可选）", keyEnv); form->addRow("API 密钥（留空则不更改）", key);
    layout->addLayout(form);
    auto *persist = new QCheckBox("将新输入的密钥保存到系统凭据库", &dialog); persist->setChecked(true); layout->addWidget(persist);
    const QString source = existing.isEmpty() ? "未设置" : request("keySource", {{"providerId", existing.value("id")}}).toString();
    auto *keyInfo = new QLabel("当前密钥来源：" + source + "。相同密钥槽的模型共用一个 API 密钥；密钥不会写入 SQLite。", &dialog);
    keyInfo->setWordWrap(true); layout->addWidget(keyInfo);
    auto *clearKey = new QPushButton("清除已保存密钥", &dialog); clearKey->setEnabled(!existing.isEmpty()); layout->addWidget(clearKey);
    connect(clearKey, &QPushButton::clicked, &dialog, [this, existing, keyInfo]() {
        if (request("clearProviderKey", {{"providerId", existing.value("id")}}).toBool()) {
            keyInfo->setText("已清除该连接的系统凭据和本次运行密钥；环境变量如仍存在会继续生效。"); refreshKeyStatus();
        }
    });
    layout->addWidget(new QLabel("保存后自动测试连接；OpenAI 兼容地址可填基础地址或完整 /chat/completions 端点。", &dialog));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); layout->addWidget(buttons);
    QString savedId = existing.value("id").toString();
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [this, &dialog, &savedId, existing, name, kind, url, model, keyEnv, key, persist, platform, credentialRef, imageInput, videoInput]() {
        if (model->text().trimmed().isEmpty()) { QMessageBox::warning(&dialog, "缺少模型 ID", "请填写服务商提供的准确模型 ID。"); return; }
        QJsonArray modalities{"text"};
        if (imageInput->isChecked()) modalities.append("image");
        if (videoInput->isChecked()) modalities.append("video");
        const QJsonObject p{{"id", savedId}, {"name", name->text().trimmed()}, {"kind", kind->currentText()}, {"url", url->text().trimmed()}, {"model", model->text().trimmed()}, {"keyEnv", keyEnv->text().trimmed()}, {"platformId", platform->currentData().toString()}, {"credentialRef", credentialRef->text().trimmed()}, {"modalities", modalities}, {"enabled", existing.value("enabled").toBool(true)}};
        const QString id = request("saveProvider", {{"provider", p}}).toString();
        if (id.isEmpty()) { QMessageBox::warning(&dialog, "连接配置无效", backend_.lastError()); return; }
        savedId = id;
        if (!key->text().isEmpty() && !request("setProviderKey", {{"providerId", id}, {"key", key->text()}, {"persist", persist->isChecked()}}).toBool()) {
            QMessageBox::warning(&dialog, "密钥保存失败", backend_.lastError() + "\n连接配置已保存，可取消勾选系统凭据库后重试。"); return;
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    refreshProviders(); providerCombo_->setCurrentIndex(providerCombo_->findData(savedId)); refreshKeyStatus();
    testSelectedProvider();
}
void MainWindow::testSelectedProvider() {
    const QString id = providerCombo_->currentData().toString();
    if (id.isEmpty()) { statusBar()->showMessage("请先建立模型连接", 10000); return; }
    if (request("testProvider", {{"providerId", id}}).toBool()) statusBar()->showMessage("正在测试模型连接…", 20000);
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
                                    ? "立即补充当前任务；下一次模型请求将看到这条指示" : QString());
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
        auto *chip = new QPushButton((supportsAttachmentMime(attachment.mime) ? QString() : QStringLiteral("⚠ "))
                                     + (attachment.mime.startsWith("image/") || attachment.name.endsWith(".png", Qt::CaseInsensitive)
                                      ? "▧  " : attachment.name.endsWith(".mp4", Qt::CaseInsensitive) ? "▶  " : "▤  ")
                                     + attachment.name + "  ×", attachmentStrip_);
        chip->setObjectName("attachmentChip");
        chip->setToolTip("移除附件：" + attachment.name);
        QPixmap image;
        if (!attachment.bytes.isEmpty()) image.loadFromData(attachment.bytes);
        else if (!attachment.path.isEmpty() && attachment.path.endsWith(".png", Qt::CaseInsensitive)) image.load(attachment.path);
        if (!image.isNull()) chip->setIcon(QIcon(image.scaled(38, 38, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        connect(chip, &QPushButton::clicked, this, [this, i]() {
            if (i < stagedAttachments_.size()) stagedAttachments_.removeAt(i);
            renderAttachmentStrip();
        });
        layout->addWidget(chip);
    }
    layout->addStretch();
    attachmentStrip_->setVisible(!stagedAttachments_.isEmpty());
    updateAttachmentControls();
}
void MainWindow::sendMessage() {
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
                              || data.value("sessionId").toString() == sessionId_))
        statusBar()->showMessage(data.value("text").toString());
    else if (name == "providerTest") {
        const QString message = data.value("message").toString();
        statusBar()->showMessage(message, 20000);
        if (data.value("providerId").toString() == providerCombo_->currentData().toString()) {
            if (data.value("success").toBool()) QMessageBox::information(this, "模型连接测试", message);
            else QMessageBox::warning(this, "模型连接测试失败", message);
        }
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
