#include "../apps/desktop/backend_client.hpp"
#include "../apps/desktop/mainwindow.hpp"
#include "../apps/desktop/model_call_page.hpp"
#include "../apps/desktop/workflow_editor.hpp"
#include "../apps/desktop/workflow_designer.hpp"
#include <QMessageBox>
#include <QMouseEvent>
#include <QDialogButtonBox>
#include "../apps/desktop/theme.hpp"

#include <QApplication>
#include <QAction>
#include <QComboBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGuiApplication>
#include <QImage>
#include <QInputDialog>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStatusBar>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QTableWidget>
#include <QThread>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <QTreeWidget>
#include <QUrl>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <functional>

// Intercept file URLs so the offscreen test never starts a real file manager.
class ProjectFolderReceiver final : public QObject {
    Q_OBJECT
public:
    QUrl opened;
    Q_INVOKABLE void record(const QUrl &url) { opened = url; }
};

namespace {
void check(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

bool waitUntil(const std::function<bool()> &condition, int timeoutMs = 10000) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
        QThread::msleep(8);
    }
    return condition();
}

double contrastRatio(const QColor &first, const QColor &second) {
    const auto luminance = [](const QColor &color) {
        const auto linear = [](double component) {
            const double value = component / 255.0;
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.red()) + 0.7152 * linear(color.green())
               + 0.0722 * linear(color.blue());
    };
    const double a = luminance(first), b = luminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

int nodeCount(QGraphicsView *view) {
    int count = 0;
    for (QGraphicsItem *item : view->scene()->items())
        if (dynamic_cast<QGraphicsRectItem *>(item)) ++count;
    return count;
}

QColor cardFillSample(QGraphicsView *view, QGraphicsRectItem *card) {
    QImage image(218, 104, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    view->scene()->render(&painter, QRectF(0, 0, 218, 104), card->sceneBoundingRect());
    return image.pixelColor(125, 54);
}

QVector<QGraphicsRectItem *> orderedCards(QGraphicsView *view) {
    QVector<QGraphicsRectItem *> result;
    for (QGraphicsItem *item : view->scene()->items())
        if (auto *card = dynamic_cast<QGraphicsRectItem *>(item)) result.push_back(card);
    std::sort(result.begin(), result.end(), [](const auto *left, const auto *right) {
        return left->scenePos().x() < right->scenePos().x();
    });
    return result;
}

QSet<QString> flowKinds(QGraphicsView *view) {
    QSet<QString> kinds;
    for (QGraphicsItem *item : view->scene()->items())
        if (auto *card = dynamic_cast<QGraphicsRectItem *>(item)) {
            const QString kind = card->data(1).toString();
            if (!kind.isEmpty()) kinds.insert(kind);
        }
    return kinds;
}

QGraphicsRectItem *flowCard(QGraphicsView *view, const QString &kind) {
    for (QGraphicsItem *item : view->scene()->items())
        if (auto *card = dynamic_cast<QGraphicsRectItem *>(item);
            card && card->data(1).toString() == kind) return card;
    return nullptr;
}

QVector<QGraphicsRectItem *> flowCards(QGraphicsView *view, const QString &kind) {
    QVector<QGraphicsRectItem *> cards;
    for (QGraphicsItem *item : view->scene()->items())
        if (auto *card = dynamic_cast<QGraphicsRectItem *>(item);
            card && card->data(1).toString() == kind) cards.push_back(card);
    std::sort(cards.begin(), cards.end(), [](const auto *left, const auto *right) {
        return left->scenePos().y() < right->scenePos().y();
    });
    return cards;
}

QGraphicsRectItem *flowCardById(QGraphicsView *view, const QString &id) {
    for (QGraphicsItem *item : view->scene()->items())
        if (auto *card = dynamic_cast<QGraphicsRectItem *>(item);
            card && card->data(0).toString() == id) return card;
    return nullptr;
}

QString statusText(WorkflowEditor *editor) {
    for (QLabel *label : editor->findChildren<QLabel *>())
        if (label->text().startsWith(QStringLiteral("状态："))) return label->text();
    return {};
}

QPlainTextEdit *traceDetail(WorkflowEditor *editor) {
    for (QPlainTextEdit *edit : editor->findChildren<QPlainTextEdit *>())
        if (edit->isReadOnly()) return edit;
    return nullptr;
}

QJsonObject capturedRequest(BackendClient &backend, const QString &itemId) {
    QString requestBody;
    int offset = 0;
    for (int page = 0; page < 100; ++page) {
        const QJsonObject reply = backend.call("modelCallDetail", {{"itemId", itemId},
            {"bodyOffset", offset}, {"bodyLimit", 8192}});
        check(reply.value("ok").toBool(), "read a saved model request page");
        const QJsonObject result = reply.value("result").toObject();
        check(result.value("bodyOffset").toInt() == offset, "request page starts at expected offset");
        requestBody += result.value("requestBodyText").toString();
        if (!result.value("hasMore").toBool()) {
            check(requestBody.size() == result.value("requestBodyChars").toInt(),
                  "captured request page lengths cover entire sent body");
            return QJsonDocument::fromJson(requestBody.toUtf8()).object();
        }
        const int next = result.value("bodyNextOffset").toInt();
        check(next > offset, "model request pagination advances");
        offset = next;
    }
    check(false, "model request pagination finishes");
    return {};
}

QTreeWidgetItem *sessionItem(QTreeWidget *navigation, const QString &sessionId) {
    for (int project = 0; project < navigation->topLevelItemCount(); ++project) {
        QTreeWidgetItem *group = navigation->topLevelItem(project);
        for (int session = 0; session < group->childCount(); ++session) {
            QTreeWidgetItem *item = group->child(session);
            if (item->data(0, Qt::UserRole + 1).toString() == sessionId) return item;
        }
    }
    return nullptr;
}

void convertToLegacyTrace(const QString &databasePath, const QString &turnId) {
    const QString connectionName = "workflow-desktop-legacy-fixture";
    {
        QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", connectionName);
        database.setDatabaseName(databasePath);
        check(database.open(), "open isolated fixture database");
        {
            QSqlQuery snapshots(database);
            snapshots.prepare("DELETE FROM model_call_details WHERE turn_id=?");
            snapshots.addBindValue(turnId);
            check(snapshots.exec(), "remove model request snapshots from legacy fixture");
            QSqlQuery erase(database);
            erase.prepare("DELETE FROM turn_events WHERE turn_id=? AND "
                          "(type='workflow.snapshot' OR type LIKE 'agent.%' OR type LIKE 'model.%')");
            erase.addBindValue(turnId);
            check(erase.exec(), "erase newer workflow-only events from fixture");

            QVector<QPair<qint64, QJsonObject>> changed;
            QSqlQuery events(database);
            events.prepare("SELECT id,data FROM turn_events WHERE turn_id=? AND type LIKE 'item.%'");
            events.addBindValue(turnId);
            check(events.exec(), "read legacy item events");
            while (events.next()) {
                QJsonObject data = QJsonDocument::fromJson(events.value(1).toString().toUtf8()).object();
                data.remove("agentId"); data.remove("agentName");
                changed.push_back({events.value(0).toLongLong(), data});
            }
            check(!changed.isEmpty(), "fixture contains observable item events");
            events.finish();
            for (const auto &row : changed) {
                QSqlQuery update(database);
                update.prepare("UPDATE turn_events SET data=? WHERE id=?");
                update.addBindValue(QString::fromUtf8(QJsonDocument(row.second).toJson(QJsonDocument::Compact)));
                update.addBindValue(row.first);
                check(update.exec(), "strip agent tags from legacy event");
            }
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}
}

int main(int argc, char **argv) {
    auto mark = [](const char *stage) { std::fprintf(stdout, "workflow-desktop: %s\n", stage); std::fflush(stdout); };
    // This test renders the real Widgets UI without touching or unlocking the desktop.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    mark("application");
    QApplication::setOrganizationName("Workbench Test");
    QApplication::setApplicationName("Workflow Desktop Test");
    {
        const auto fenced = QStringLiteral("```json\r\n[{\"result\":\"资料\"}]\r\n```");
        ModelCallPage page("fencedAnswer", {{{}, fenced}}, ModelCallPage::Kind::Document, nullptr);
        check(page.beautify() && page.formatName() == "JSON"
                  && page.displayedText().contains("\n    ") && page.displayedText().contains("\"result\": \"资料\""),
              "a JSON array in a Markdown fence is indented");
        page.showOriginal();
        check(page.displayedText() == fenced, "fenced original preserves line endings and delimiters");
    }
    const auto capture=[&](QWidget *view,const QString &name) {
        const auto dir=qEnvironmentVariable("WORKBENCH_CHAT_SCREENSHOTS");
        if (!dir.isEmpty()) {
            app.processEvents();
            check(QDir().mkpath(dir) && view->grab().save(dir+"/"+name+".png"),"chat screenshot");
        }
    };

    QTemporaryDir temp;
    check(temp.isValid(), "temporary UI profile");
    const QString projectPath = temp.path() + "/project";
    check(QDir().mkpath(projectPath), "temporary project directory");

    QTcpServer mock;
    check(mock.listen(QHostAddress::LocalHost), "local mock model listens");
    int requests = 0;
    int progressRequests = 0;
    int budgetRequests = 0;
    int approvalScopeRequests = 0;
    QVector<QJsonObject> submittedRequests;
    bool holdNextModelResponse = false;
    QTcpSocket *heldSocket = nullptr;
    QByteArray heldResponse;
    QObject::connect(&mock, &QTcpServer::newConnection, &mock, [&]() {
        auto *socket = mock.nextPendingConnection();
        auto *buffer = new QByteArray;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, buffer]() {
            *buffer += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = buffer->indexOf("\r\n\r\n");
            if (split < 0) return;
            int length = 0;
            for (const QByteArray &line : buffer->left(split).split('\n'))
                if (line.toLower().startsWith("content-length:")) length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (buffer->size() < split + 4 + length) return;
            socket->setProperty("answered", true);
            const QByteArray requestBody = buffer->mid(split + 4, length);
            if (requestBody.contains("PEARL") && requestBody.contains("knowledge")) {
                check(!QJsonDocument::fromJson(requestBody).object().contains("tools"),
                      "model trial cannot call tools");
                const auto decision=QJsonDocument(QJsonObject{{"port","knowledge"},{"reason","用户想核实公开资料"}}).toJson(QJsonDocument::Compact);
                const QJsonObject msg{{"role","assistant"},{"content",QString::fromUtf8(decision)}};
                const auto result=QJsonDocument(QJsonObject{{"choices",QJsonArray{QJsonObject{{"message",msg}}}}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                              +QByteArray::number(result.size())+"\r\n\r\n"+result);
                socket->disconnectFromHost();
                return;
            }
            submittedRequests.push_back(QJsonDocument::fromJson(requestBody).object());
            ++requests;
            const bool progressCase = requestBody.contains("PROGRESS_UI_CASE");
            const bool budgetCase = requestBody.contains("BUDGET_UI_CASE");
            const bool approvalScopeCase = requestBody.contains("SCOPE_UI_CASE");
            if (progressCase) ++progressRequests;
            if (budgetCase) ++budgetRequests;
            if (approvalScopeCase) ++approvalScopeRequests;
            const QByteArray answer = budgetCase ? "budget loop response"
                                      : progressCase ? "background progress response"
                                      : approvalScopeCase ? "scope approval response"
                                      : requests == 1 ? R"({"status":"checking workspace"})"
                                      : requests == 2 ? "exploration complete"
                                      : requests == 4 ? "requesting command"
                                      : "delivery complete";
            QJsonObject message{{"role", "assistant"}, {"content", QString::fromLatin1(answer)}};
            if (requests==3)
                message.insert("content",QStringLiteral("已检查项目目录。界面、任务执行和工作流配置分开维护。\n\n"
                    "## 从哪里开始阅读\n\n"
                    "- **桌面交互**  从 `MainWindow` 查看对话和输入框。\n"
                    "- **任务执行**  在后端跟踪模型请求和工具结果。\n"
                    "- **工作流**  按节点和连线查看一次任务的实际路径。\n\n"
                    "可以从终端查看当前配置。\n\n```shell\nworkbench workflow show global\n```\n\n"
                    "本次只读取了目录，没有修改文件。"));
            if (requests == 1)
                message.insert("tool_calls", QJsonArray{QJsonObject{
                    {"id", "list-1"}, {"type", "function"},
                    {"function", QJsonObject{{"name", "list_files"}, {"arguments", "{}"}}}}});
            if (requests == 4)
                message.insert("tool_calls", QJsonArray{QJsonObject{
                    {"id", "command-approval"}, {"type", "function"},
                    {"function", QJsonObject{{"name", "run_command"},
                                              {"arguments", "{\"command\":\"echo SHOULD_NOT_RUN > denied-marker.txt\"}"}}}}});
            if (budgetCase && budgetRequests <= 10)
                message.insert("tool_calls", QJsonArray{QJsonObject{
                    {"id", QStringLiteral("budget-list-%1").arg(budgetRequests)}, {"type", "function"},
                    {"function", QJsonObject{{"name", "list_files"}, {"arguments", "{}"}}}}});
            if (approvalScopeCase && approvalScopeRequests % 2 == 1)
                message.insert("tool_calls", QJsonArray{QJsonObject{
                    {"id", QStringLiteral("scope-echo-%1").arg(approvalScopeRequests)}, {"type", "function"},
                    {"function", QJsonObject{{"name", "run_command"},
                        {"arguments", "{\"command\":\"echo SCOPE_UI_MARKER\"}"}}}}});
            if (progressCase && progressRequests == 1) {
#ifdef Q_OS_WIN
                const QString command = QStringLiteral("echo WB_PROGRESS:{\"percent\":25,\"stage\":\"copy\"} & ping -n 8 127.0.0.1 >nul & echo WB_PROGRESS:{\"percent\":100,\"stage\":\"done\"}");
#else
                const QString command = QStringLiteral("printf 'WB_PROGRESS:{\"percent\":25,\"stage\":\"copy\"}\\n'; sleep 6; printf 'WB_PROGRESS:{\"percent\":100,\"stage\":\"done\"}\\n'");
#endif
                const QJsonObject arguments{{"title", "Progress UI test"}, {"command", command}, {"timeout_ms", 30000}};
                message.insert("tool_calls", QJsonArray{QJsonObject{
                    {"id", "progress-ui-job"}, {"type", "function"},
                    {"function", QJsonObject{{"name", "start_background_job"},
                        {"arguments", QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}}}}});
            }
            const QJsonObject payload{{"choices", QJsonArray{QJsonObject{{"message", message}}}},
                {"usage", QJsonObject{{"prompt_tokens", 10}, {"completion_tokens", 2}}}};
            const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
            const QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                                        + QByteArray::number(body.size()) + "\r\n\r\n" + body;
            if (holdNextModelResponse) {
                holdNextModelResponse = false;
                heldSocket = socket;
                heldResponse = response;
                return;
            }
            socket->write(response);
            socket->flush();
            socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer]() {
            delete buffer;
            socket->deleteLater();
        });
    });

    BackendClient backend;
    check(backend.start(temp.path() + "/data"), "start desktop backend");
    mark("backend");
    const QJsonObject created = backend.call("addProject", {{"path", projectPath}, {"name", "mycodex"}});
    check(created.value("ok").toBool() && !created.value("result").toString().isEmpty(), "create UI project");
    const QString projectId = created.value("result").toString();
    const QString systemSentinel = QStringLiteral("## 项目检查约定\n\nMODEL_CALL_SYSTEM_SENTINEL: use the project rules for this task.");
    check(backend.call("setPrompt", {{"scope", "project"}, {"projectId", projectId},
                                     {"text", systemSentinel}}).value("ok").toBool(),
          "save identifiable system context for model detail verification");
    const QJsonObject providerReply = backend.call("saveProvider", {{"provider", QJsonObject{
        {"name", "UI mock"}, {"kind", "openai"},
        {"url", "http://127.0.0.1:" + QString::number(mock.serverPort()) + "/v1"},
        {"model", "ui-mock-model"}}}});
    check(providerReply.value("ok").toBool(), "create local mock provider");
    const QString providerId = providerReply.value("result").toString();
    const QJsonObject sessionReply = backend.call("addSession", {{"projectId", projectId},
                                                              {"title", "了解项目结构"}, {"providerId", providerId}});
    check(sessionReply.value("ok").toBool(), "create workflow session");
    const QString sessionId = sessionReply.value("result").toString();
    check(!providerId.isEmpty() && !sessionId.isEmpty(), "mock provider and session IDs");

    MainWindow window(backend);
    window.show();
    app.processEvents();
    mark("mainwindow");
    capture(&window,"welcome");
    {
        auto *input = window.findChild<QPlainTextEdit *>("composer");
        check(input && input->isVisible() && input->toPlainText().isEmpty(), "empty composer is visible");
        window.activateWindow();
        input->setFocus();
        check(waitUntil([&] { return input->hasFocus(); }), "composer receives input method focus");
        const auto placeholder = input->placeholderText();
        check(!placeholder.isEmpty(), "empty composer offers a prompt");
        const auto preedit = [&](const QString &pinyin) {
            QInputMethodEvent event(pinyin, {});
            QApplication::sendEvent(input, &event);
            app.processEvents();
            check(input->textCursor().block().layout()->preeditAreaText() == pinyin
                      && input->toPlainText().isEmpty() && requests == 0,
                  "IME preedit stays in the layout without committing or submitting a draft");
            check(input->placeholderText() == (pinyin.isEmpty() ? placeholder : QString()),
                  "preedit hides the prompt and cancelling restores it");
        };
        preedit("ni");
        preedit("nihao");
        capture(input->parentWidget(), "composer-ime");
        preedit({});
        preedit("nihao");
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("你好"));
        QApplication::sendEvent(input, &commit);
        app.processEvents();
        check(input->toPlainText() == QStringLiteral("你好") && requests == 0,
              "committing a Chinese candidate only fills the draft");
        QInputMethodEvent nextWord(QStringLiteral("shi"), {});
        QApplication::sendEvent(input, &nextWord);
        auto *send = window.findChild<QPushButton *>("sendButton");
        check(send && send->isEnabled(), "send control available for an existing draft");
        send->click();
        app.processEvents();
        check(input->toPlainText() == QStringLiteral("你好") && requests == 0,
              "send cannot submit a partial draft while the next word is being composed");
        QInputMethodEvent cancel;
        QApplication::sendEvent(input, &cancel);
        input->clear();
        app.processEvents();
        check(input->toPlainText().isEmpty() && input->placeholderText() == placeholder,
              "clearing a committed candidate restores the original prompt");
    }
    auto *menu=window.findChild<QMenu *>("appSettingsMenu");
    check(menu,"settings menu exists");
    for (auto *a:menu->actions())
        check(!a->text().contains("模型连接") && !a->text().contains("测试当前连接"),"model management has one home");
    auto *filter=window.findChild<QLineEdit *>("sessionSearch");
    auto *tree=window.findChild<QTreeWidget *>("navigation");
    check(filter && tree && tree->topLevelItemCount()>0,"session filter available");
    filter->setText("missing_search_fixture"); check(tree->topLevelItem(0)->isHidden(),"filter hides unmatched projects");
    filter->setText(QDir::toNativeSeparators(QFileInfo(projectPath).canonicalFilePath()));
    check(!tree->topLevelItem(0)->isHidden(),"filter matches native project paths");
    filter->setText("项目结构"); check(!tree->topLevelItem(0)->isHidden(),"filter finds conversation by title");
    filter->clear();
    auto *textOnlyScreenshot = window.findChild<QPushButton *>("screenshotButton");
    auto *textOnlyAttachment = window.findChild<QPushButton *>("attachButton");
    check(textOnlyScreenshot && !textOnlyScreenshot->isEnabled() && textOnlyAttachment && textOnlyAttachment->isEnabled(),
          "text-only model disables screenshot while allowing text file attachments");
    check(!window.findChild<QPushButton *>("generalFlowButton"), "one workflow entry in desktop");
    auto *resourceCenter = window.findChild<QPushButton *>("resourceCenterButton");
    check(resourceCenter && resourceCenter->isVisible(), "resource center has a prominent desktop entry");
    resourceCenter->click(); app.processEvents();
    auto *resources = window.findChild<QDialog *>("capabilityDialog");
    auto *resourceTabs = resources ? resources->findChild<QTabWidget *>("resourceTabs") : nullptr;
    auto *resourceTable = resources ? resources->findChild<QTableWidget *>("capabilityTable") : nullptr;
    check(resources && resources->isVisible() && resourceTabs && resourceTabs->count() == 4
          && resourceTable && resourceTable->rowCount() >= 1,
          "resource center lists search sources, builtins, models and agents");
    auto *manage=window.findChild<QPushButton *>("manageModels");
    check(manage,"direct model shortcut");
    manage->click(); app.processEvents();
    auto *newModel=resources->findChild<QPushButton *>("addModelButton");
    check(resourceTabs->currentIndex()==2 && newModel && newModel->isVisible(),"model shortcut focuses existing capability center");
    capture(resources,"models");
    auto *modelTable=resources->findChild<QTableWidget *>("resourceModelsTable");
    check(modelTable && !modelTable->findItems("本地 Ollama",Qt::MatchExactly).isEmpty(),
          "built-in Ollama connection is recognizable in older databases");
    QTimer::singleShot(0,resources,[&]{
        auto *d=resources->findChild<QDialog *>("modelConnectionDialog");
        check(d && d->isVisible(),"model editor opens");
        auto *platform=d->findChild<QComboBox *>("modelPlatform");
        auto *modality=d->findChild<QComboBox *>("modelModality");
        auto *preset=d->findChild<QComboBox *>("modelPreset");
        auto *credential=d->findChild<QComboBox *>("modelCredentialRef");
        check(platform && modality && preset && credential && platform->currentData()=="zhizengzeng"
              && platform->findData("aggregator")>=0 && platform->findData("ollama")>=0
              && credential->currentText()=="zhizengzeng:default","aggregate provider and shared key available");
        modality->setCurrentIndex(modality->findData("video"));
        check(preset->count()>1,"video model presets");
        preset->setCurrentIndex(1);
        check(preset->currentData().toJsonObject().value("modalities").toArray().contains("video")
              && !d->findChild<QLineEdit *>("modelId")->text().isEmpty(),"modality applies a catalog model");
        capture(d,"model-editor");
        platform->setCurrentIndex(platform->findData("ollama"));
        check(credential->currentText().isEmpty() && d->findChild<QComboBox *>("modelProtocol")->currentData()=="ollama"
              && d->findChild<QLineEdit *>("modelUrl")->text()=="http://127.0.0.1:11434",
              "switching to Ollama drops the aggregator slot and selects local settings");
        d->reject();
    });
    newModel->click();
    check(requests==0,"opening the catalog never starts a model call");
    resources->close();
    auto *themeSystem = window.findChild<QAction *>("themeSystemAction");
    auto *themeDark = window.findChild<QAction *>("themeDarkAction");
    auto *themeLight = window.findChild<QAction *>("themeLightAction");
    check(themeSystem && themeDark && themeLight,
          "desktop exposes system, dark and light appearance controls");
    int lightWindowLevel = 0, darkWindowLevel = 0;
    for (QAction *action : {themeLight, themeDark}) {
        action->trigger();
        app.processEvents();
        const QPalette palette = app.palette();
        if (action == themeLight) lightWindowLevel = palette.color(QPalette::Window).lightness();
        else darkWindowLevel = palette.color(QPalette::Window).lightness();
        for (QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive})
            check(contrastRatio(palette.color(group, QPalette::Highlight),
                                palette.color(group, QPalette::HighlightedText)) >= 4.5,
                  "selected text remains readable with and without navigation focus");
    }
    check(lightWindowLevel > darkWindowLevel + 100,
          "appearance controls switch between distinct light and dark palettes");
    themeSystem->trigger();
    app.processEvents();
    check(ThemeManager::instance().mode() == ThemeMode::System && themeSystem->isChecked(),
          "system appearance mode remains selectable");
    themeDark->trigger();
    app.processEvents();
    auto *open = window.findChild<QPushButton *>("workflowButton");
    check(open && open->isEnabled(), "workflow entry visible");
    open->click();
    app.processEvents();
    mark("editor opened");

    auto *editor = dynamic_cast<WorkflowDesigner *>(window.findChild<QDialog *>("workflowDesigner"));
    check(editor && editor->isVisible(), "header opens live workflow designer");
    auto *canvas = editor->findChild<QGraphicsView *>("workflowCanvas");
    auto *add = editor->findChild<QPushButton *>("addWorkflowAgentButton");
    auto *save = editor->findChild<QPushButton *>("saveWorkflowButton");
    auto *summary = editor->findChild<QLabel *>("workflowSummary");
    check(canvas && add && save && summary, "workflow editing controls available");
    check(flowCards(canvas,"condition").size()==1 && flowCardById(canvas,"intent")
          && flowCards(canvas,"agent").size()==4,"editable default graph contains the actual decision and four roles");
    auto *configureCapabilities = editor->findChild<QPushButton *>("configureCapabilitiesButton");
    check(configureCapabilities, "workflow exposes source configuration");
    bool sawCapabilityDialog = false;
    QTimer::singleShot(0, &window, [&]() {
        auto *dialog = editor->findChild<QDialog *>("capabilityDialog");
        sawCapabilityDialog = dialog && dialog->findChild<QTableWidget *>("capabilityTable")
            && dialog->findChild<QPushButton *>("saveCapabilityButton");
        if (dialog) dialog->close();
    });
    configureCapabilities->click();
    check(sawCapabilityDialog, "source editor opens from workflow");
    ThemeManager::instance().setMode(ThemeMode::Light);
    app.processEvents();
    const QColor lightCard = cardFillSample(canvas, flowCardById(canvas,"researcher"));
    ThemeManager::instance().setMode(ThemeMode::Dark);
    app.processEvents();
    const QColor darkCard = cardFillSample(canvas, flowCardById(canvas,"researcher"));
    check(lightCard.lightness() > darkCard.lightness() + 60,
          "workflow cards change to a readable light palette and back to dark");
    editor->previewInput(QStringLiteral("帮我搜下 PEARL 虚拟币的信息"));
    app.processEvents();
    check(summary->text().contains("模型") && requests==0 && !save->isEnabled(),
          "typing a sample leaves actual model decisions for explicit execution");
    const auto designShot = qEnvironmentVariable("WORKBENCH_DESIGN_SCREENSHOT");
    QTimer::singleShot(0,editor,[&] {
        auto *dialog=QApplication::activeModalWidget();
        auto *choice=dialog->findChild<QComboBox *>("trialProvider");
        check(choice && choice->findData(providerId)>=0,"trial offers the configured model");
        choice->setCurrentIndex(choice->findData(providerId));
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    editor->findChild<QPushButton *>("previewWorkflowButton")->click();
    check(waitUntil([&]{return summary->text().contains("用户想核实公开资料");}) &&
              summary->text().contains("资料助手") && requests==0,
          "explicit model trial selects the connected target without running it");
    if (!designShot.isEmpty()) check(editor->grab().save(designShot), "save workflow designer screenshot");
    const auto confirmTemplate = [] {
        auto *confirm = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        check(confirm, "template replacement requires confirmation");
        confirm->button(QMessageBox::Yes)->click();
    };
    QTimer::singleShot(0,editor,confirmTemplate);
    editor->findChild<QPushButton *>("directTemplateButton")->click();
    editor->findChild<QPushButton *>("workflowRulesButton")->click();
    check(waitUntil([&]{return editor->findChild<QPlainTextEdit *>("workflowRule") != nullptr;}),
          "judge rule can be edited from the same canvas");
    auto *stage=editor->findChild<QComboBox *>("workflowStage");
    stage->setCurrentIndex(stage->findData("judge"));
    editor->findChild<QPlainTextEdit *>("workflowRule")->setPlainText(
        QStringLiteral("测试通用结束条件：根据实际结果决定是否继续"));
    canvas->scene()->clearSelection();
    flowCardById(canvas,"agent-1")->setSelected(true);
    app.processEvents();
    add->click();
    app.processEvents();
    mark("agent added");
    check(flowCards(canvas,"agent").size() == 2 && save->isEnabled(), "adding agent updates editable graph");
    save->click();
    app.processEvents();
    mark("saved");
    check(backend.call("getGeneralFlowRules").value("result").toObject().value("rules")
                  .toObject().value("judge").toString().contains(QStringLiteral("测试通用结束条件")),
          "workflow rule saved with agents and branches");
    const QJsonObject readBack = backend.call("getGlobalWorkflow");
    check(readBack.value("ok").toBool(), "read saved workflow through RPC");
    const QJsonObject definition = readBack.value("result").toObject();
    check(definition.value("revision").toInt() == 1
              && definition.value("nodes").toArray().size() == 4
              && definition.value("edges").toArray().size() == 3,
          "UI save persisted executable graph");
    check(!save->isEnabled(), "editor clean after save");

    editor->close();
    app.processEvents();
    mark("template editor closed");

    QEventLoop completedLoop;
    bool completed = false;
    bool succeeded = false;
    QObject::connect(&backend, &BackendClient::eventReceived, &completedLoop,
                     [&](const QString &name, const QJsonObject &data) {
        if (name != "turnCompleted" || data.value("sessionId").toString() != sessionId) return;
        completed = true;
        succeeded = data.value("status").toString() == "completed";
        completedLoop.quit();
    });
    const QJsonObject startReply = backend.call("start", {{"sessionId", sessionId},
                                                          {"prompt", QStringLiteral("帮我梳理一下这个项目的结构，应该从哪里开始阅读？")},
                                                          {"providerId", providerId}});
    check(startReply.value("ok").toBool(), "start two-agent workflow over RPC");
    const QString turnId = startReply.value("result").toObject().value("turnId").toString();
    check(!turnId.isEmpty(), "turn ID returned");
    QTimer::singleShot(10000, &completedLoop, &QEventLoop::quit);
    if (!completed) completedLoop.exec();
    check(completed && succeeded && requests == 3, "two-agent turn completed with tool and three local model calls");
    check(submittedRequests.size() == 3
              && submittedRequests.first().value("messages").toArray().first().toObject().value("content").toString().contains(systemSentinel)
              && submittedRequests.first().value("messages").toArray().first().toObject().value("content").toString().contains(QStringLiteral("测试通用结束条件"))
              && submittedRequests.first().value("messages").toArray().at(1).toObject().value("content") == QStringLiteral("帮我梳理一下这个项目的结构，应该从哪里开始阅读？"),
          "mock received project system context and user question");
    mark("workflow turn completed");
    auto *transcript=window.findChild<QTextBrowser *>("chatView");
    check(transcript && waitUntil([&]{return transcript->toPlainText().contains("从哪里开始阅读")
                  && transcript->toPlainText().contains("分支到新聊天");}),"reply and actions visible");
    check(!transcript->toPlainText().contains("exploration complete") &&
          !transcript->toPlainText().contains("## 从哪里开始阅读"),"handoff folded and markdown rendered");
    capture(&window,"chat");
    {
        const auto code=transcript->document()->find("workbench workflow show global");
        check(!code.isNull(),"markdown code block exists");
        const QPoint position(transcript->viewport()->width()-62,transcript->cursorRect(code).top()-18);
        for (auto type:{QEvent::MouseButtonPress,QEvent::MouseButtonRelease}) {
            QMouseEvent click(type,position,transcript->viewport()->mapToGlobal(position),Qt::LeftButton,
                              type==QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(transcript->viewport(),&click);
        }
        check(QGuiApplication::clipboard()->text().trimmed()=="workbench workflow show global","copy only the code");
    }
    transcript->anchorClicked(QUrl("workbench://turn/"+turnId));
    check(transcript->toPlainText().contains("exploration complete") && transcript->toPlainText().contains("列出项目文件"),
          "expand turn to see agent handoff and tool");
    capture(&window,"expanded");
    transcript->anchorClicked(QUrl("workbench://turn/"+turnId));
    themeLight->trigger();
    capture(&window,"light");
    window.resize(860,640);
    capture(&window,"small");
    window.resize(1320,850);
    themeDark->trigger();

    const QJsonArray storedEvents = backend.call("events", {{"sessionId", sessionId}}).value("result").toArray();
    const QJsonArray savedNodes = definition.value("nodes").toArray();
    const QString firstAgentId = savedNodes.at(1).toObject().value("id").toString();
    const QString secondAgentId = savedNodes.at(2).toObject().value("id").toString();
    QSet<QString> completedAgents;
    QSet<QString> agentsWithCompletedItems;
    bool snapshot = false, firstAgentTool = false;
    for (const QJsonValue &value : storedEvents) {
        const QJsonObject event = value.toObject();
        if (event.value("turnId").toString() != turnId) continue;
        if (event.value("type") == "workflow.snapshot")
            snapshot = event.value("data").toObject().value("definition").toObject().value("revision").toInt() == 1;
        if (event.value("type") == "agent.completed")
            completedAgents.insert(event.value("data").toObject().value("agentId").toString());
        if (event.value("type") == "item.completed") {
            const QJsonObject data = event.value("data").toObject();
            agentsWithCompletedItems.insert(data.value("agentId").toString());
            if (data.value("name") == "list_files" && data.value("agentId") == firstAgentId)
                firstAgentTool = true;
        }
    }
    check(snapshot && completedAgents.contains(firstAgentId) && completedAgents.contains(secondAgentId)
              && agentsWithCompletedItems.contains(firstAgentId)
              && agentsWithCompletedItems.contains(secondAgentId) && firstAgentTool,
          "stored trace records both executed agents, a real tool, and workflow snapshot");

    const auto openHistory = [&](const QString &id) {
        auto *chat = window.findChild<QTextBrowser *>("chatView");
        check(chat, "chat transcript exists");
        chat->anchorClicked(QUrl("workbench://flow/" + id));
        app.processEvents();
    };
    openHistory(turnId);
    const auto dialogs = window.findChildren<QDialog *>("workflowEditor");
    check(!dialogs.isEmpty(), "history editor exists");
    auto *historyEditor = dynamic_cast<WorkflowEditor *>(dialogs.last());
    check(historyEditor && historyEditor->isVisible(), "reopen workflow history editor");
    auto *historyCanvas = historyEditor->findChild<QGraphicsView *>("workflowCanvas");
    check(historyCanvas && nodeCount(historyCanvas) == 4, "historical workflow has four nodes");
    QComboBox *runSelector = nullptr;
    for (QComboBox *candidate : historyEditor->findChildren<QComboBox *>())
        if (candidate->findData(turnId) >= 0) { runSelector = candidate; break; }
    check(runSelector, "history selector contains executed turn");
    runSelector->setCurrentIndex(runSelector->findData(turnId));
    app.processEvents();
    check(nodeCount(historyCanvas) == 4
              && !historyEditor->findChild<QPushButton *>("addWorkflowAgentButton")
              && !historyEditor->findChild<QPushButton *>("saveWorkflowButton"),
          "historical turn renders a read-only graph");

    QPlainTextEdit *detail = traceDetail(historyEditor);
    auto *back = historyEditor->findChild<QPushButton *>("backToWorkflowButton");
    auto *breadcrumb = historyEditor->findChild<QLabel *>("workflowBreadcrumb");
    check(detail && back && breadcrumb, "nested workflow navigation and detail controls available");
    check(orderedCards(historyCanvas).size() == 4, "historical scene has two agent cards");
    const QString screenshot = qEnvironmentVariable("WORKBENCH_UI_SCREENSHOT");
    for (int agent = 0; agent < 2; ++agent) {
        const QVector<QGraphicsRectItem *> cards = orderedCards(historyCanvas);
        historyCanvas->scene()->clearSelection();
        cards.at(agent + 1)->setSelected(true);
        app.processEvents();
        app.processEvents();
        check(back->isVisible() && breadcrumb->text().contains(QStringLiteral("内部流程")),
              "clicking historical agent opens its visual inner workflow");
        const QSet<QString> kinds = flowKinds(historyCanvas);
        check(kinds.contains("input") && kinds.contains("model") && kinds.contains("result")
                  && (agent != 0 || kinds.contains("tool")),
              "inner workflow draws observed model, tool and result nodes");
        check(statusText(historyEditor).contains("completed")
                  && statusText(historyEditor).contains("ui-mock-model"),
              "selected historical agent shows completed state and model");
        const auto modelCards = flowCards(historyCanvas, "model");
        check(modelCards.size() == (agent == 0 ? 2 : 1),
              "inner workflow has one model node per real model request");
        auto *modelCard = modelCards.first();
        check(modelCard && !modelCard->data(0).toString().isEmpty(), "inner model card maps to stored item");
        historyCanvas->scene()->clearSelection();
        modelCard->setSelected(true);
        app.processEvents();
        check(detail->toPlainText().contains("itemId") && detail->toPlainText().contains("completed"),
              "selecting model step shows its persisted event details");
        const QString modelItemId = modelCard->data(0).toString();
        const QJsonObject modelSnapshotReply = backend.call("modelCallDetail", {{"itemId", modelItemId}});
        check(modelSnapshotReply.value("ok").toBool(), "model call request snapshot available through RPC");
        const QJsonObject modelSnapshot = modelSnapshotReply.value("result").toObject();
        check(modelSnapshot.value("systemPrompt").toString().contains(systemSentinel)
                  && modelSnapshot.value("turnPrompt") == QStringLiteral("帮我梳理一下这个项目的结构，应该从哪里开始阅读？")
                  && modelSnapshot.value("model") == "ui-mock-model",
              "model call snapshot retains its actual system context, original question and model");
        check(capturedRequest(backend, modelItemId) == submittedRequests.at(agent == 0 ? 0 : 2),
              "saved model request exactly matches the JSON received by the mock provider");
        check(detail->toPlainText().contains(QStringLiteral("【系统提示词】"))
                  && detail->toPlainText().contains(systemSentinel)
                  && detail->toPlainText().contains(QStringLiteral("【模型返回】"))
                  && detail->toPlainText().contains("ui-mock-model"),
              "model node renders readable prompt, answer and model information");
        if (agent == 0) {
            check(modelSnapshot.value("latestInputRole") == "user"
                      && modelSnapshot.value("latestInput") == QStringLiteral("帮我梳理一下这个项目的结构，应该从哪里开始阅读？")
                      && detail->toPlainText().contains("checking workspace"),
                  "first model call shows the actual user question and returned answer");
            auto *fullCallButton = historyEditor->findChild<QPushButton *>("fullModelCallButton");
            check(fullCallButton && fullCallButton->isVisible(),
                  "model node offers full call inspection");
            fullCallButton->click();
            app.processEvents();
            auto *fullCallDialog = historyEditor->findChild<QDialog *>("modelCallDialog");
            auto *callTabs = fullCallDialog ? fullCallDialog->findChild<QTabWidget *>("modelCallTabs") : nullptr;
            auto *systemPage = fullCallDialog ? fullCallDialog->findChild<QPlainTextEdit *>("modelCallSystemPrompt") : nullptr;
            auto *questionPage = fullCallDialog ? fullCallDialog->findChild<QPlainTextEdit *>("modelCallMessages") : nullptr;
            auto *answerPage = fullCallDialog ? fullCallDialog->findChild<QPlainTextEdit *>("modelCallResponse") : nullptr;
            auto *requestPage = fullCallDialog ? fullCallDialog->findChild<QPlainTextEdit *>("modelCallRequestBody") : nullptr;
            auto *beautify = fullCallDialog ? fullCallDialog->findChild<QPushButton *>("modelCallBeautifyButton") : nullptr;
            auto *copyRaw = fullCallDialog ? fullCallDialog->findChild<QPushButton *>("modelCallCopyRawButton") : nullptr;
            check(fullCallDialog && fullCallDialog->isVisible() && callTabs && callTabs->count() == 4
                      && systemPage && questionPage && answerPage && requestPage
                      && beautify && copyRaw,
                  "full model call opens four readable detail pages");
            check(!fullCallDialog->findChild<QPushButton *>("modelCallShowRawButton"),
                  "one toggle handles both beautify and restore");
            const auto originalQuestion = questionPage->toPlainText();
            const auto originalAnswer = answerPage->toPlainText();
            check(systemPage->toPlainText().contains(systemSentinel)
                      && questionPage->toPlainText().contains(QStringLiteral("帮我梳理一下这个项目的结构，应该从哪里开始阅读？"))
                      && answerPage->toPlainText().contains("checking workspace")
                      && QJsonDocument::fromJson(requestPage->toPlainText().toUtf8()).object() == submittedRequests.at(0),
                  "full call pages show the actual prompt, question, response and sent request");
            const auto selectCallTab = [&](const QString &title) {
                for (int i = 0; i < callTabs->count(); ++i) {
                    if (callTabs->tabText(i) != title) continue;
                    callTabs->setCurrentIndex(i);
                    app.processEvents();
                    return;
                }
                check(false, "model call tab exists");
            };
            const auto toggleReady = [&](bool formatted) {
                return beautify->isVisible() && beautify->isEnabled()
                       && beautify->text() == (formatted ? QStringLiteral("还原") : QStringLiteral("美化"));
            };
            const auto restorePage = [&](QPlainTextEdit *original, const QString &expected) {
                check(toggleReady(true), "the active formatted page offers restore");
                beautify->click();
                app.processEvents();
                check(original->isVisible() && original->toPlainText() == expected && toggleReady(false),
                      "restore recovers the exact original and re-enables beautify on the same button");
            };
            const auto previewPage = [&](QPlainTextEdit *original) {
                check(original->isVisible() && toggleReady(false), "the current page is in its original view");
                beautify->click();
                app.processEvents();
                auto *preview = fullCallDialog->findChild<QTextBrowser *>(original->objectName() + "Preview");
                check(preview && preview->isVisible() && !original->isVisible() && toggleReady(true),
                      "beautify previews the active page and offers the original");
                return preview;
            };
            check(beautify->text() == QStringLiteral("美化"), "format-neutral beautify action");
            auto *systemPreview = previewPage(systemPage);
            const auto heading = systemPreview->document()->find(QStringLiteral("项目检查约定"));
            check(!heading.isNull() && heading.blockFormat().headingLevel() == 2
                      && !systemPreview->toPlainText().contains(QStringLiteral("## 项目检查约定")),
                  "system instructions render Markdown headings");
            capture(fullCallDialog, "call-markdown");
            selectCallTab(QStringLiteral("请求消息"));
            auto *questionPreview = previewPage(questionPage);
            check(questionPreview->toPlainText().contains(modelSnapshot.value("turnPrompt").toString()),
                  "message preview retains the original question");
            selectCallTab(QStringLiteral("模型返回"));
            auto *answerPreview = previewPage(answerPage);
            const auto rendered = answerPreview->toPlainText();
            check(rendered.contains("\n  ") && rendered.contains("\"status\": \"checking workspace\"")
                      && rendered.contains("list_files"),
                  "JSON answer is indented independently of its label and tool calls");
            capture(fullCallDialog, "call-answer");
            auto *copyCurrent = fullCallDialog->findChild<QPushButton *>("modelCallCopyButton");
            check(copyCurrent && !copyRaw->isVisible(), "raw request controls only appear on the request tab");
            copyCurrent->click();
            check(QGuiApplication::clipboard()->text() == rendered, "copy current page copies the active preview");
            selectCallTab(QStringLiteral("系统提示词"));
            check(systemPreview->isVisible() && toggleReady(true), "switching back retains the Markdown preview");
            restorePage(systemPage, modelSnapshot.value("systemPrompt").toString());
            previewPage(systemPage);
            restorePage(systemPage, modelSnapshot.value("systemPrompt").toString());
            selectCallTab(QStringLiteral("模型返回"));
            check(answerPreview->isVisible() && toggleReady(true),
                  "restoring the system prompt leaves the response preview untouched");
            restorePage(answerPage, originalAnswer);
            selectCallTab(QStringLiteral("请求消息"));
            check(questionPreview->isVisible(), "the message preview survives restores on other tabs");
            restorePage(questionPage, originalQuestion);
            selectCallTab(QStringLiteral("原始请求"));
            check(requestPage->isVisible() && requestPage->toPlainText().contains('\n')
                      && requestPage->lineWrapMode() == QPlainTextEdit::WidgetWidth
                      && toggleReady(true),
                  "complete JSON opens pretty printed with long-line wrapping");
            restorePage(requestPage, modelSnapshot.value("requestBodyText").toString());
            beautify->click();
            check(QJsonDocument::fromJson(requestPage->toPlainText().toUtf8()).object() == submittedRequests.at(0)
                      && requestPage->toPlainText().contains('\n') && toggleReady(true),
                  "beautify button restores indented valid JSON");
            capture(fullCallDialog, "call-json");
            copyRaw->click();
            check(QGuiApplication::clipboard()->text() == modelSnapshot.value("requestBodyText").toString(),
                  "copy raw request keeps the original payload while pretty view is visible");
            restorePage(requestPage, modelSnapshot.value("requestBodyText").toString());
            fullCallDialog->close();
            app.processEvents();
            historyCanvas->scene()->clearSelection();
            modelCards.at(1)->setSelected(true);
            app.processEvents();
            const QJsonObject afterToolReply = backend.call("modelCallDetail", {{"itemId", modelCards.at(1)->data(0).toString()}});
            check(afterToolReply.value("ok").toBool()
                      && afterToolReply.value("result").toObject().value("latestInputRole") == "tool"
                      && !afterToolReply.value("result").toObject().value("latestInput").toString().isEmpty(),
                  "second model call identifies the actual tool result instead of inventing a user question");
            check(capturedRequest(backend, modelCards.at(1)->data(0).toString()) == submittedRequests.at(1),
                  "tool follow-up request exactly matches what the provider received");
            check(detail->toPlainText().contains("exploration complete")
                      && detail->toPlainText().contains(QStringLiteral("工具")),
                  "model detail distinguishes tool follow-up from the original question");
            auto *toolCard = flowCard(historyCanvas, "tool");
            check(toolCard && toolCard->data(0).toString() == "list-1", "actual tool call is a visual node");
            historyCanvas->scene()->clearSelection();
            toolCard->setSelected(true);
            app.processEvents();
            check(detail->toPlainText().contains("list_files"), "clicking tool node shows actual tool details");
            if (!screenshot.isEmpty()) {
                check(QDir().mkpath(QFileInfo(screenshot).absolutePath()), "create screenshot directory");
                check(historyEditor->grab().save(screenshot), "save inner workflow screenshot");
            }
        } else {
            check(modelSnapshot.value("latestInputRole") == "user"
                      && modelSnapshot.value("latestInput").toString().contains("exploration complete")
                      && detail->toPlainText().contains("从哪里开始阅读"),
                  "second agent model detail shows the real handoff input and returned answer");
        }
        back->click();
        app.processEvents();
        check(!back->isVisible() && nodeCount(historyCanvas) == 4,
              "back navigation restores the outer two-agent graph");
    }
    mark("nested history inspected");

    if (!screenshot.isEmpty()) mark("inner screenshot");
    historyEditor->close();
    mark("close returned");
    app.processEvents();
    mark("editor closed");

    QEventLoop approvalLoop;
    bool approvalSeen = false;
    QJsonObject requestedApproval;
    QObject::connect(&backend, &BackendClient::eventReceived, &approvalLoop,
                     [&](const QString &name, const QJsonObject &data) {
        if (name != "approval" || data.value("sessionId").toString() != sessionId) return;
        requestedApproval = data;
        approvalSeen = true;
        approvalLoop.quit();
    });
    const QJsonObject commandTurnReply = backend.call("start", {{"sessionId", sessionId},
        {"prompt", "check approval presentation"}, {"providerId", providerId}});
    if (!commandTurnReply.value("ok").toBool())
        std::fprintf(stderr, "command review start RPC error: %s\n",
                     commandTurnReply.value("error").toString().toUtf8().constData());
    check(commandTurnReply.value("ok").toBool(), "start command review turn");
    const QString commandTurnId = commandTurnReply.value("result").toObject().value("turnId").toString();
    check(!commandTurnId.isEmpty(), "command review turn ID");
    QTimer::singleShot(10000, &approvalLoop, &QEventLoop::quit);
    if (!approvalSeen) approvalLoop.exec();
    check(approvalSeen && requestedApproval.value("name") == "run_command",
          "model command request reaches approval gate");
    auto *reviewPanel = window.findChild<QWidget *>("reviewPanel");
    auto *reviewTitle = window.findChild<QLabel *>("reviewTitle");
    auto *reviewDetails = window.findChild<QPlainTextEdit *>("reviewDetails");
    check(reviewPanel && reviewPanel->isVisible() && reviewTitle && reviewDetails,
          "approval review card is visible in the conversation");
    capture(&window,"approval");
    window.resize(860,640);
    app.processEvents();
    capture(&window,"approval-small");
    const auto *narrowHint = reviewPanel->findChild<QLabel *>("approvalScopeHint");
    check(narrowHint && reviewDetails->geometry().bottom() < narrowHint->geometry().top(),
          "narrow approval card keeps the scope notice clear of the command preview");
    window.resize(1320,850);
    check(reviewTitle->text().contains(QStringLiteral("待批准运行命令"))
              && reviewDetails->toPlainText().contains("echo SHOULD_NOT_RUN > denied-marker.txt")
              && reviewDetails->toPlainText().contains(projectPath)
              && reviewDetails->toPlainText().contains(QStringLiteral("解释器："))
              && reviewDetails->toPlainText().contains(QStringLiteral("执行智能体："))
              && reviewDetails->toPlainText().contains(QStringLiteral("需确认的原因：")),
          "command review card shows the reason, agent, command and working directory");
    bool scopeShown = false;
    QPushButton *reject = nullptr;
    for (QLabel *label : reviewPanel->findChildren<QLabel *>())
        if (label->text().contains(QStringLiteral("程序名"))) scopeShown = true;
    for (QPushButton *button : reviewPanel->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("拒绝")) reject = button;
    check(scopeShown && reject && reject->isVisible(), "approval scope and reject action are clear");
    if (requestedApproval.value("requiresExplicitApproval").toBool()) {
        auto *turnExact = window.findChild<QPushButton *>("approveTurnButton");
        auto *sessionExact = window.findChild<QPushButton *>("approveSessionButton");
        check(turnExact && sessionExact && turnExact->isVisible() && sessionExact->isVisible()
                  && turnExact->text() == QStringLiteral("本次回答批准同程序")
                  && sessionExact->text() == QStringLiteral("本会话批准同程序")
                  && window.findChild<QLabel *>("approvalScopeHint")->text()
                         .contains(QStringLiteral("程序名")),
              "risky command card offers program-name turn and session grants");
    }

    QEventLoop commandCompletedLoop;
    bool commandCompleted = false;
    QObject::connect(&backend, &BackendClient::eventReceived, &commandCompletedLoop,
                     [&](const QString &name, const QJsonObject &data) {
        if (name == "turnCompleted" && data.value("turnId").toString() == commandTurnId) {
            commandCompleted = true;
            commandCompletedLoop.quit();
        }
    });
    reject->click();
    QTimer::singleShot(10000, &commandCompletedLoop, &QEventLoop::quit);
    if (!commandCompleted) commandCompletedLoop.exec();
    check(commandCompleted && requests == 6
              && !QFileInfo::exists(projectPath + "/denied-marker.txt"),
          "rejected command did not run and agents continued");
    mark("command review inspected");

    openHistory(commandTurnId);
    const auto approvalDialogs = window.findChildren<QDialog *>("workflowEditor");
    check(!approvalDialogs.isEmpty(), "approval trace editor exists");
    auto *approvalEditor = dynamic_cast<WorkflowEditor *>(approvalDialogs.last());
    check(approvalEditor && approvalEditor->isVisible(), "approval trace editor opened");
    for (QComboBox *candidate : approvalEditor->findChildren<QComboBox *>())
        if (candidate->findData(commandTurnId) >= 0) {
            candidate->setCurrentIndex(candidate->findData(commandTurnId)); break;
        }
    app.processEvents();
    auto *approvalCanvas = approvalEditor->findChild<QGraphicsView *>("workflowCanvas");
    check(approvalCanvas && nodeCount(approvalCanvas) == 4, "approval turn keeps its two-agent outer graph");
    const auto approvalAgents = orderedCards(approvalCanvas);
    approvalCanvas->scene()->clearSelection();
    approvalAgents.at(1)->setSelected(true);
    app.processEvents();
    app.processEvents();
    auto *requestNode = flowCardById(approvalCanvas, "command-approval");
    auto *gateNode = flowCardById(approvalCanvas, "gate:command-approval");
    auto *resultNode = flowCardById(approvalCanvas, "result:command-approval");
    check(requestNode && gateNode && resultNode
              && requestNode->data(1).toString() == "tool" && gateNode->data(1).toString() == "gate"
              && resultNode->data(1).toString() == "result"
              && requestNode->scenePos().y() < gateNode->scenePos().y()
              && gateNode->scenePos().y() < resultNode->scenePos().y(),
          "inner graph orders command request, approval, and rejected tool result");
    auto *approvalDetail = traceDetail(approvalEditor);
    check(approvalDetail, "approval inner detail available");
    approvalCanvas->scene()->clearSelection();
    gateNode->setSelected(true);
    app.processEvents();
    check(approvalDetail->toPlainText().contains("declined")
              && approvalDetail->toPlainText().contains("run_command"),
          "approval graph node shows the declined decision");
    approvalCanvas->scene()->clearSelection();
    resultNode->setSelected(true);
    app.processEvents();
    check(approvalDetail->toPlainText().contains(QStringLiteral("拒绝")),
          "tool result node shows rejection outcome");
    approvalEditor->close();
    app.processEvents();
    mark("approval inner flow inspected");

    convertToLegacyTrace(temp.path() + "/data/workbench.sqlite", turnId);
    openHistory(turnId);
    const auto legacyDialogs = window.findChildren<QDialog *>("workflowEditor");
    check(!legacyDialogs.isEmpty(), "legacy history editor exists");
    auto *legacyEditor = dynamic_cast<WorkflowEditor *>(legacyDialogs.last());
    check(legacyEditor && legacyEditor->isVisible(), "legacy history editor opened");
    for (QComboBox *candidate : legacyEditor->findChildren<QComboBox *>())
        if (candidate->findData(turnId) >= 0) { candidate->setCurrentIndex(candidate->findData(turnId)); break; }
    app.processEvents();
    auto *legacyCanvas = legacyEditor->findChild<QGraphicsView *>("workflowCanvas");
    check(legacyCanvas && nodeCount(legacyCanvas) == 3,
          "old turn without workflow snapshot is represented as one observed agent");
    const auto legacyCards = orderedCards(legacyCanvas);
    legacyCanvas->scene()->clearSelection();
    legacyCards.at(1)->setSelected(true);
    app.processEvents();
    app.processEvents();
    auto *legacyBack = legacyEditor->findChild<QPushButton *>("backToWorkflowButton");
    check(legacyBack && legacyBack->isVisible(), "legacy agent opens its inner observed flow");
    const QSet<QString> oldKinds = flowKinds(legacyCanvas);
    check(oldKinds.contains("model") && oldKinds.contains("tool") && oldKinds.contains("result"),
          "legacy flow graph uses saved model and tool items without invented agents");
    auto *legacyTool = flowCard(legacyCanvas, "tool");
    check(legacyTool && legacyTool->data(0).toString() == "list-1", "legacy tool node keeps actual item ID");
    legacyCanvas->scene()->clearSelection();
    legacyTool->setSelected(true);
    app.processEvents();
    check(traceDetail(legacyEditor)->toPlainText().contains("list_files"),
          "legacy tool node reveals its saved details");
    auto *legacyModel = flowCard(legacyCanvas, "model");
    check(legacyModel, "legacy model node remains visible");
    legacyCanvas->scene()->clearSelection();
    legacyModel->setSelected(true);
    app.processEvents();
    check(traceDetail(legacyEditor)->toPlainText().contains(QStringLiteral("当时未记录系统提示词和完整请求")),
          "legacy model detail does not fabricate a historical system prompt");
    legacyBack->click();
    app.processEvents();
    check(nodeCount(legacyCanvas) == 3, "legacy back navigation restores one-agent outer graph");
    legacyEditor->close();
    app.processEvents();
    mark("legacy history inspected");

    auto *templateEditor = new WorkflowDesigner(backend, &window);
    templateEditor->show(); app.processEvents();
    auto *templateCanvas = templateEditor->findChild<QGraphicsView *>("workflowCanvas");
    auto *templateButton = templateEditor->findChild<QPushButton *>("threeAgentTemplateButton");
    auto *templateSave = templateEditor->findChild<QPushButton *>("saveWorkflowButton");
    check(templateCanvas && templateButton && templateButton->isVisible() && templateSave,
          "template action available on unified workflow");
    auto *specialists=templateEditor->findChild<QPushButton *>("specialistTemplateButton");
    check(specialists,"specialist preset available");
    QTimer::singleShot(0,templateEditor,confirmTemplate);
    specialists->click();
    templateEditor->previewInput("帮我搜下 PEARL 虚拟币的信息");
    app.processEvents();
    check(flowCards(templateCanvas,"agent").size()==4 && flowCardById(templateCanvas,"researcher")
              && flowCardById(templateCanvas,"operator") && flowCardById(templateCanvas,"developer")
              && flowCardById(templateCanvas,"general"),"all four candidate roles share one graph");
    const auto drag=[&](QPoint from, QPoint to) {
        auto *viewport=templateCanvas->viewport();
        const auto send=[&](QEvent::Type type,QPoint local,Qt::MouseButton changed,Qt::MouseButtons buttons) {
            QMouseEvent mouse(type,local,viewport->mapToGlobal(local),changed,buttons,Qt::NoModifier);
            QApplication::sendEvent(viewport,&mouse);
        };
        send(QEvent::MouseButtonPress,from,Qt::LeftButton,Qt::LeftButton);
        send(QEvent::MouseMove,(from+to)/2,Qt::NoButton,Qt::LeftButton);
        send(QEvent::MouseMove,to,Qt::NoButton,Qt::LeftButton);
        send(QEvent::MouseButtonRelease,to,Qt::LeftButton,Qt::NoButton);
        app.processEvents();
    };
    const auto center=[&](const QString &id) {
        return templateCanvas->mapFromScene(flowCardById(templateCanvas,id)->sceneBoundingRect().center());
    };
    const auto original=flowCardById(templateCanvas,"researcher")->pos();
    drag(center("researcher"),center("researcher")+QPoint(16,14));
    check(waitUntil([&]{return flowCardById(templateCanvas,"researcher")->pos()!=original;}),
          "dragging a card changes the node position");
    QGraphicsItem *port=nullptr;
    for (auto *item:templateCanvas->scene()->items())
        if (item->data(1)=="output" && item->data(0)=="intent" && item->data(2)=="knowledge") port=item;
    check(port,"condition has real output handles");
    drag(templateCanvas->mapFromScene(port->scenePos()),center("developer"));
    auto pointsTo=[&](const QString &to) {
        for (auto *item:templateCanvas->scene()->items())
            if (item->data(0)=="edge:intent:knowledge") return item->data(3)==to;
        return false;
    };
    check(waitUntil([&]{return pointsTo("developer") && !templateSave->isEnabled();}),
          "dragging an existing edge reconnects it and invalidates an orphan branch");
    templateEditor->findChild<QPushButton *>("undoWorkflowButton")->click();
    check(waitUntil([&]{return pointsTo("researcher") && templateSave->isEnabled();}),"undo restores valid connections");
    QTimer::singleShot(0,templateEditor,confirmTemplate);
    templateEditor->findChild<QPushButton *>("loopTemplateButton")->click();
    check(flowCardById(templateCanvas,"review") && flowCardById(templateCanvas,"improve")
        && templateSave->isEnabled(),"loop template has connected body and exit");
    if (!designShot.isEmpty()) check(templateEditor->grab().save(designShot+".loop.png"),"save loop preview");
    QTimer::singleShot(0,templateEditor,confirmTemplate);
    templateButton->click();
    app.processEvents();
    check(flowCards(templateCanvas,"agent").size()==3 && templateSave->isEnabled()
          && flowCardById(templateCanvas,"plan") && flowCardById(templateCanvas,"implement")
          && flowCardById(templateCanvas,"verify"),"team preset creates the three executable nodes");
    templateSave->click();
    app.processEvents();
    const QJsonObject templateReadBack = backend.call("getGlobalWorkflow").value("result").toObject();
    check(templateReadBack.value("revision").toInt() == 2
              && templateReadBack.value("nodes").toArray().size() == 5,
          "saving project template persists three agents for future turns");
    templateEditor->close();
    app.processEvents();
    mark("three-agent template inspected");

    window.close();
    mark("mainwindow closed");

    // A running turn must not turn another project's composer into a steer box.
    // The second project must run concurrently while the first model response is held.
    const QString secondProjectPath = temp.path() + "/第二项目 #2";
    check(QDir().mkpath(secondProjectPath), "create second temporary project directory");
    const QJsonObject secondProjectReply = backend.call("addProject", {{"path", secondProjectPath},
        {"name", "Isolated project B"}});
    check(secondProjectReply.value("ok").toBool(), "create isolated project B");
    const QString secondProjectId = secondProjectReply.value("result").toString();
    const QJsonObject secondSessionReply = backend.call("addSession", {{"projectId", secondProjectId},
        {"title", "新对话"}, {"providerId", providerId}});
    check(secondSessionReply.value("ok").toBool(), "create new conversation in project B");
    const QString secondSessionId = secondSessionReply.value("result").toString();
    check(!secondProjectId.isEmpty() && !secondSessionId.isEmpty(), "second project and session IDs");

    holdNextModelResponse = true;
    const QJsonObject activeTurnReply = backend.call("start", {{"sessionId", sessionId},
        {"prompt", "active task in project A"}, {"providerId", providerId}});
    check(activeTurnReply.value("ok").toBool(), "start project A turn before switching projects");
    const QString activeTurnId = activeTurnReply.value("result").toObject().value("turnId").toString();
    check(!activeTurnId.isEmpty(), "project A active turn ID");
    QEventLoop heldLoop;
    QTimer heldPoll;
    QObject::connect(&heldPoll, &QTimer::timeout, &heldLoop, [&]() {
        if (heldSocket) heldLoop.quit();
    });
    heldPoll.start(10);
    QTimer::singleShot(5000, &heldLoop, &QEventLoop::quit);
    if (!heldSocket) heldLoop.exec();
    heldPoll.stop();
    check(heldSocket && !heldResponse.isEmpty(), "project A request is held by local mock provider");

    MainWindow crossProjectWindow(backend);
    crossProjectWindow.show();
    app.processEvents();
    auto *navigation = crossProjectWindow.findChild<QTreeWidget *>("navigation");
    auto *sendButton = crossProjectWindow.findChild<QPushButton *>("sendButton");
    auto *composer = crossProjectWindow.findChild<QPlainTextEdit *>("composer");
    check(navigation && sendButton && composer, "cross-project composer controls are addressable");
    QTreeWidgetItem *secondConversation = sessionItem(navigation, secondSessionId);
    check(secondConversation, "project B new conversation is in navigation");
    navigation->setCurrentItem(secondConversation);
    app.processEvents();
    check(sendButton->isEnabled() && sendButton->text() == QStringLiteral("发送"),
          "new project B conversation remains sendable while A runs");
    {
        ProjectFolderReceiver receiver;
        QDesktopServices::setUrlHandler("file", &receiver, "record");
        const auto checkFolderMenu = [&](const QString &id, bool projectRow, const QString &path) {
            auto *conversation = sessionItem(navigation, id);
            check(conversation && conversation->parent(), "project context target exists");
            auto *target = projectRow ? conversation->parent() : conversation;
            if (id == sessionId && projectRow)
                check(target->toolTip(0).contains("运行中"), "active project has status appended to tooltip");
            navigation->scrollToItem(target);
            const auto point = navigation->visualItemRect(target).center();
            check(navigation->itemAt(point) == target, "context menu targets the visible project or session");
            auto *viewport = navigation->viewport();
            const auto globalPoint = viewport->mapToGlobal(point);
            QMouseEvent press(QEvent::MouseButtonPress, point, globalPoint, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, point, globalPoint, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(viewport, &press);
            QApplication::sendEvent(viewport, &release);
            const QString expected = QFileInfo(path).canonicalFilePath();
            receiver.opened = QUrl();
            QGuiApplication::clipboard()->clear();
            bool inspected = false;
            QTimer::singleShot(0, &crossProjectWindow, [&] {
                QPointer<QMenu> popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!popup) popup = crossProjectWindow.findChild<QMenu *>("navigationMenu");
                check(popup && popup->isVisible(), "navigation context menu is visible");
                auto *open = popup->findChild<QAction *>("openProjectFolderAction");
                auto *copyPath = popup->findChild<QAction *>("copyProjectPathAction");
                check(open && open->isEnabled() && copyPath && copyPath->isEnabled(),
                      "project and session menus offer open folder and copy path");
                if (projectRow && id == sessionId) capture(popup.data(), "project-menu");
                copyPath->trigger();
                open->trigger();
                if (popup) popup->close();
                inspected = true;
            });
            QContextMenuEvent context(QContextMenuEvent::Mouse, point, globalPoint);
            QApplication::sendEvent(viewport, &context);
            check(waitUntil([&] { return inspected; }), "project folder actions triggered");
            app.processEvents();
            check(QGuiApplication::clipboard()->text() == QDir::toNativeSeparators(expected),
                  "copy path uses the clicked project directory without tooltip status");
            check(receiver.opened.isLocalFile() && QDir::cleanPath(receiver.opened.toLocalFile()) == expected,
                  "open folder uses the clicked project local URL");
            check(navigation->currentItem() && navigation->currentItem() == sessionItem(navigation, secondSessionId),
                  "project folder actions leave the selected conversation unchanged");
        };
        checkFolderMenu(sessionId, true, projectPath);
        checkFolderMenu(sessionId, false, projectPath);
        checkFolderMenu(secondSessionId, true, secondProjectPath);
        QDesktopServices::unsetUrlHandler("file");
        composer->setFocus();
    }
    const QString secondPrompt = QStringLiteral("ISOLATED_PROJECT_B_PROMPT: inspect this new project");
    QEventLoop concurrentLoop;
    bool activeCompleted = false, secondStarted = false, secondCompleted = false;
    QObject::connect(&backend, &BackendClient::eventReceived, &concurrentLoop,
                     [&](const QString &name, const QJsonObject &data) {
        if (name == "turnCompleted" && data.value("turnId") == activeTurnId) activeCompleted = true;
        if (data.value("sessionId") == secondSessionId && name == "turnStarted") secondStarted = true;
        if (data.value("sessionId") == secondSessionId && name == "turnCompleted") {
            secondCompleted = data.value("status") == "completed";
            concurrentLoop.quit();
        }
    });
    composer->setPlainText(secondPrompt);
    sendButton->click();
    app.processEvents();
    QTimer::singleShot(15000, &concurrentLoop, &QEventLoop::quit);
    if (!secondCompleted) concurrentLoop.exec();
    check(secondStarted && secondCompleted && !activeCompleted && heldSocket,
          "project B starts and finishes while project A's model response remains held");
    bool firstTaskStillActive = false;
    for (const QJsonValue &value : backend.call("activeTasks").value("result").toArray()) {
        const QJsonObject task = value.toObject();
        if (task.value("sessionId") == sessionId && task.value("turnId") == activeTurnId)
            firstTaskStillActive = true;
    }
    check(firstTaskStillActive, "project A is still active after concurrent project B completes");
    for (const QJsonValue &value : backend.call("messages", {{"sessionId", sessionId}}).value("result").toArray())
        check(!value.toObject().value("content").toString().contains(secondPrompt),
              "project B prompt never enters project A messages");

    QEventLoop activeLoop;
    QObject::connect(&backend, &BackendClient::eventReceived, &activeLoop,
                     [&](const QString &name, const QJsonObject &data) {
        if (name == "turnCompleted" && data.value("turnId") == activeTurnId)
            activeLoop.quit();
    });
    heldSocket->write(heldResponse);
    heldSocket->flush();
    heldSocket->disconnectFromHost();
    heldSocket = nullptr;
    heldResponse.clear();
    QTimer::singleShot(15000, &activeLoop, &QEventLoop::quit);
    if (!activeCompleted) activeLoop.exec();
    check(activeCompleted,
          "project A completes after its held model response is released");
    const QJsonArray secondTurns = backend.call("turns", {{"sessionId", secondSessionId}}).value("result").toArray();
    check(secondTurns.size() == 1 && secondTurns.first().toObject().value("prompt") == secondPrompt,
          "project B prompt is a separate turn in its own conversation");
    for (const QJsonValue &value : backend.call("messages", {{"sessionId", sessionId}}).value("result").toArray())
        check(!value.toObject().value("content").toString().contains(secondPrompt),
              "project B prompt is never recorded as a steer in project A");
    crossProjectWindow.close();
    mark("cross-project concurrency inspected");

    const QJsonObject progressSessionReply = backend.call("addSession", {{"projectId", secondProjectId},
        {"title", "Background progress"}, {"providerId", providerId}});
    check(progressSessionReply.value("ok").toBool(), "create progress UI conversation");
    const QString progressSessionId = progressSessionReply.value("result").toString();
    MainWindow progressWindow(backend);
    progressWindow.show();
    app.processEvents();
    auto *progressNavigation = progressWindow.findChild<QTreeWidget *>("navigation");
    auto *progressChat = progressWindow.findChild<QTextBrowser *>("chatView");
    check(progressNavigation && progressChat, "progress conversation controls visible");
    QTreeWidgetItem *progressConversation = sessionItem(progressNavigation, progressSessionId);
    check(progressConversation, "progress session is in navigation");
    progressNavigation->setCurrentItem(progressConversation);
    app.processEvents();

    bool backgroundApproval = false;
    bool backgroundTurnComplete = false;
    QString progressTurnId;
    QObject::connect(&backend, &BackendClient::eventReceived, &progressWindow,
                     [&](const QString &name, const QJsonObject &data) {
        if (data.value("sessionId").toString() != progressSessionId) return;
        if (name == "approval" && data.value("name") == "start_background_job")
            backgroundApproval = true;
        if (name == "turnCompleted" && data.value("turnId").toString() == progressTurnId)
            backgroundTurnComplete = true;
    });
    const QJsonObject progressTurnReply = backend.call("start", {{"sessionId", progressSessionId},
        {"prompt", "PROGRESS_UI_CASE: launch a long copy"}, {"providerId", providerId}});
    check(progressTurnReply.value("ok").toBool(), "start progress UI turn");
    progressTurnId = progressTurnReply.value("result").toObject().value("turnId").toString();
    check(waitUntil([&]() { return backgroundApproval; }), "background command requests approval");
    auto *progressReview = progressWindow.findChild<QPlainTextEdit *>("reviewDetails");
    auto *progressReviewTitle = progressWindow.findChild<QLabel *>("reviewTitle");
    check(progressReview && progressReviewTitle
              && progressReviewTitle->text().contains(QStringLiteral("后台任务"))
              && progressReview->toPlainText().contains("WB_PROGRESS")
              && progressReview->toPlainText().contains(projectPath) == false,
          "background approval shows task title, full command and its own project directory");
    check(progressReview->toPlainText().contains(secondProjectPath),
          "background approval displays the correct work directory");
    check(backend.call("approve", {{"turnId", progressTurnId}, {"accepted", true}}).value("ok").toBool(),
          "approve background job start");
    check(waitUntil([&]() {
        return backgroundTurnComplete
            && !backend.call("jobs", {{"sessionId", progressSessionId}}).value("result").toArray().isEmpty();
    }), "dialog turn finishes while background job remains queryable");
    const QJsonArray progressJobs = backend.call("jobs", {{"sessionId", progressSessionId}}).value("result").toArray();
    const QString progressJobId = progressJobs.first().toObject().value("jobId").toString();
    check(!progressJobId.isEmpty() && progressJobs.first().toObject().value("turnId") == progressTurnId,
          "job is linked to its source turn");
    check(waitUntil([&]() { return progressChat->toPlainText().contains(QStringLiteral("显示进度")); }),
          "completed assistant answer has a reopenable progress control");
    const QUrl jobLink(QStringLiteral("workbench://job/") + progressJobId);
    const auto toggle = [&]() {
        check(QMetaObject::invokeMethod(progressChat, "anchorClicked", Qt::DirectConnection,
                                        Q_ARG(QUrl, jobLink)), "activate progress link");
    };
    toggle();
    check(waitUntil([&]() { return progressChat->toPlainText().contains(QStringLiteral("隐藏进度")); }),
          "progress link launches separate viewer process");
    toggle();
    check(waitUntil([&]() { return progressChat->toPlainText().contains(QStringLiteral("显示进度")); }),
          "progress control hides viewer without cancelling job");
    toggle();
    check(waitUntil([&]() { return progressChat->toPlainText().contains(QStringLiteral("隐藏进度")); }),
          "progress viewer can be reopened from the conversation");
    toggle();
    check(waitUntil([&]() { return progressChat->toPlainText().contains(QStringLiteral("显示进度")); }),
          "reopened progress viewer can be hidden again");
    check(waitUntil([&]() {
        const QString state = backend.call("job", {{"jobId", progressJobId}})
                                  .value("result").toObject().value("status").toString();
        return state == "completed" || state == "failed" || state == "cancelled";
    }, 15000), "background job reaches a terminal state");
    check(backend.call("job", {{"jobId", progressJobId}}).value("result").toObject()
              .value("status") == "completed",
          "hiding and reopening progress does not cancel the running job");
    progressWindow.close();
    mark("progress viewer reopen inspected");

    check(!window.findChild<QAction *>("modelCallCheckpointAction"),
          "desktop no longer offers a fixed model-call checkpoint");
    const QJsonObject budgetSessionReply = backend.call("addSession", {{"projectId", secondProjectId},
        {"title", "Unbounded model loop UI"}, {"providerId", providerId}});
    check(budgetSessionReply.value("ok").toBool(), "create model loop conversation");
    const QString budgetSessionId = budgetSessionReply.value("result").toString();
    bool budgetPaused = false;
    QObject::connect(&backend, &BackendClient::eventReceived, &window,
                     [&](const QString &name, const QJsonObject &data) {
        if (name == "approval" && data.value("sessionId") == budgetSessionId
            && data.value("name") == "model_budget") budgetPaused = true;
    });
    const QJsonObject budgetTurnReply = backend.call("start", {{"sessionId", budgetSessionId},
        {"prompt", "BUDGET_UI_CASE: inspect files repeatedly"}, {"providerId", providerId}});
    check(budgetTurnReply.value("ok").toBool(), "start repeated local model calls");
    const QString budgetTurnId = budgetTurnReply.value("result").toObject().value("turnId").toString();
    check(waitUntil([&]() {
        const QJsonArray turns = backend.call("turns", {{"sessionId", budgetSessionId}}).value("result").toArray();
        for (const QJsonValue &value : turns) {
            const QJsonObject turn = value.toObject();
            if (turn.value("id") == budgetTurnId) return turn.value("status") == "completed";
        }
        return false;
    }, 15000), "model continues through the loop and completes without a checkpoint");
    check(budgetRequests >= 11 && !budgetPaused, "no pause after ten model calls");

    MainWindow pausedWindow(backend);
    pausedWindow.show();
    app.processEvents();
    mark("unbounded model loop UI inspected");

    const QString scopeSessionId = backend.call("addSession", {{"projectId", secondProjectId},
        {"title", "Approval scope UI"}, {"providerId", providerId}}).value("result").toString();
    check(!scopeSessionId.isEmpty(), "create approval scope conversation");
    auto *scopeNavigation = pausedWindow.findChild<QTreeWidget *>("navigation");
    check(waitUntil([&]() { return sessionItem(scopeNavigation, scopeSessionId) != nullptr; }),
          "new approval conversation appears in navigation");
    scopeNavigation->setCurrentItem(sessionItem(scopeNavigation, scopeSessionId));
    app.processEvents();
    int scopeApprovals = 0;
    QJsonObject scopePending;
    QObject::connect(&backend, &BackendClient::eventReceived, &pausedWindow,
                     [&](const QString &name, const QJsonObject &data) {
        if (name == "approval" && data.value("sessionId") == scopeSessionId
            && data.value("name") == "run_command") {
            ++scopeApprovals;
            scopePending = data;
        }
    });
    const auto scopeTurnStatus = [&](const QString &turnId) {
        for (const QJsonValue &value : backend.call("turns", {{"sessionId", scopeSessionId}}).value("result").toArray()) {
            const QJsonObject turn = value.toObject();
            if (turn.value("id") == turnId) return turn.value("status").toString();
        }
        return QString();
    };
    const auto startScopeTurn = [&](const QString &label) {
        const QJsonObject result = backend.call("start", {{"sessionId", scopeSessionId},
            {"prompt", QStringLiteral("SCOPE_UI_CASE: ") + label}, {"providerId", providerId}});
        check(result.value("ok").toBool(), "start approval scope turn");
        return result.value("result").toObject().value("turnId").toString();
    };
    const QString scopeFirstTurn = startScopeTurn("first");
    check(waitUntil([&]() { return scopeApprovals == 1; }), "opaque command reaches approval card");
    auto *scopeReview = pausedWindow.findChild<QPlainTextEdit *>("reviewDetails");
    auto *scopeHint = pausedWindow.findChild<QLabel *>("approvalScopeHint");
    auto *sessionApprove = pausedWindow.findChild<QPushButton *>("approveSessionButton");
    auto *turnApprove = pausedWindow.findChild<QPushButton *>("approveTurnButton");
    auto *scopeMode = pausedWindow.findChild<QComboBox *>("approvalMode");
    check(scopeReview && scopeHint && sessionApprove && turnApprove && scopeMode
              && !scopePending.value("requiresExplicitApproval").toBool()
              && scopeReview->toPlainText().contains(QStringLiteral("执行智能体："))
              && scopeReview->toPlainText().contains(QStringLiteral("需确认的原因："))
              && scopeReview->toPlainText().contains("echo SCOPE_UI_MARKER")
              && scopeHint->text().contains(QStringLiteral("本会话自动批准"))
              && sessionApprove->isVisible() && turnApprove->isVisible(),
          "approval card explains the command and offers turn/session scopes");
    sessionApprove->click();
    check(waitUntil([&]() { return scopeTurnStatus(scopeFirstTurn) == "completed"; }),
          "session approval completes the first command turn");
    check(backend.call("sessionAutoApprove", {{"sessionId", scopeSessionId}}).value("result").toBool(),
          "session grant saved by card");

    const QString scopeSecondTurn = startScopeTurn("second");
    check(waitUntil([&]() { return scopeTurnStatus(scopeSecondTurn) == "completed"; }),
          "session grant automatically handles the next normal command");
    check(scopeApprovals == 1 && approvalScopeRequests >= 4,
          "session grant does not create another approval card");
    check(waitUntil([&]() { return scopeMode->currentData().toInt() == 2; }),
          "composer displays the active session grant");
    scopeMode->setCurrentIndex(0);
    check(!backend.call("sessionAutoApprove", {{"sessionId", scopeSessionId}}).value("result").toBool(),
          "composer can revoke the session grant");

    const QString scopeThirdTurn = startScopeTurn("third");
    check(waitUntil([&]() { return scopeApprovals == 2; }),
          "normal command asks again after session grant is revoked");
    check(turnApprove->isVisible(), "current-answer approval button is available");
    turnApprove->click();
    check(waitUntil([&]() { return scopeTurnStatus(scopeThirdTurn) == "completed"; }),
          "current-answer approval completes its turn");
    check(!backend.call("sessionAutoApprove", {{"sessionId", scopeSessionId}}).value("result").toBool(),
          "current-answer approval does not grant future turns");
    const QString scopeFourthTurn = startScopeTurn("fourth");
    check(waitUntil([&]() { return scopeApprovals == 3; }),
          "current-answer grant expires before the next turn");
    scopeMode->setCurrentIndex(2);
    check(waitUntil([&]() { return scopeTurnStatus(scopeFourthTurn) == "completed"; }),
          "selecting session mode approves the pending normal command in one action");
    check(backend.call("sessionAutoApprove", {{"sessionId", scopeSessionId}}).value("result").toBool(),
          "selecting session mode enables the durable grant");
    const QString scopeFifthTurn = startScopeTurn("fifth");
    check(waitUntil([&]() { return scopeTurnStatus(scopeFifthTurn) == "completed"; }),
          "session grant from composer covers the next normal command");
    check(scopeApprovals == 3 && approvalScopeRequests >= 10,
          "composer grant does not create another approval card");
    scopeMode->setCurrentIndex(0);
    check(!backend.call("sessionAutoApprove", {{"sessionId", scopeSessionId}}).value("result").toBool(),
          "composer revokes the second session grant");
    const QString scopeSixthTurn = startScopeTurn("full-session");
    check(waitUntil([&]() { return scopeApprovals == 4; }), "new turn asks after scope is revoked");
    auto *fullSessionButton = pausedWindow.findChild<QPushButton *>("approveAllSessionButton");
    check(fullSessionButton && fullSessionButton->isVisible(), "review card offers full-session approval");
    fullSessionButton->click();
    check(waitUntil([&]() { return scopeTurnStatus(scopeSixthTurn) == "completed"; }),
          "full-session button approves pending ordinary command");
    check(backend.call("sessionFullAutoApprove", {{"sessionId", scopeSessionId}})
                  .value("result").toBool() && scopeMode->currentData().toInt() == 3,
          "full-session mode is visible and stored");
    scopeMode->setCurrentIndex(0);
    check(!backend.call("sessionFullAutoApprove", {{"sessionId", scopeSessionId}})
                   .value("result").toBool(), "full-session mode can be revoked");
    pausedWindow.close();
    mark("approval scopes UI inspected");
    return 0;
}

#include "workflow_desktop_test.moc"
