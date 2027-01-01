#pragma once

#include "backend_client.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QByteArray>
#include <QMainWindow>
#include <QSet>
#include <QVector>

class QComboBox;
class ConversationView;
class QLineEdit;
class QStackedWidget;
class QScrollArea;
class QTabWidget;
class QTreeWidgetItem;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QTextBrowser;
class QTimer;
class QTreeWidget;
class QWidget;

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(BackendClient &backend, QWidget *parent = nullptr);
private:
    QJsonValue request(const QString &method, const QJsonObject &params = {});
    void refresh();
    void refreshProjects();
    void refreshProviders();
    void refreshKeyStatus();
    void refreshSessions();
    void refreshFiles();
    void refreshSchedules();
    void refreshMessages();
    void refreshEvents();
    void refreshPending();
    void refreshUsage();
    void refreshJobs();
    void renderChat();
    void handleTaskEvent(const QString &name, const QJsonObject &data);
    void showProcessItem(const QString &itemId);
    void openWorkflow(const QString &turnId = {});
    void showNavigationMenu(const QPoint &position);
    void branchSession(const QString &sourceSessionId, const QString &throughMessageId = {});
    void applyTheme();
    void toggleJobViewer(const QString &jobId);
    void switchComposerDraft();
    void updateRunControls();
    void updateModelCallCount(const QJsonObject &state = {});
    void queueRefresh();
    void showReview(const QJsonObject &pending);
    void showDetails(const QString &title, const QString &content);
    void addProject();
    void addSession(QString targetProject = {});
    void openProjectFolder(const QString &id, const QString &path);
    void renameProject(const QString &id, const QString &currentName);
    void changeProjectPath(const QString &id, const QString &currentPath);
    void deleteProject(const QString &id, const QString &name);
    void renameSession(const QString &id, const QString &currentTitle);
    void deleteSession(const QString &id, const QString &title);
    void addSchedule();
    void openCapabilities(bool models);
    void filterNavigation();
    void toggleSidebar(bool visible);
    void updateWelcome();
    void setConversationHeading(QTreeWidgetItem *item);
    void adjustComposer();
    void resizeEvent(QResizeEvent *event) override;
    void editPrompts();
    void sendMessage();
    void stageFile(const QString &path);
    void stageImage(const QByteArray &png);
    void renderAttachmentStrip();
    bool supportsAttachmentMime(const QString &mime) const;
    void updateAttachmentControls();
    void decide(bool accepted);
    void onEvent(const QString &name, const QJsonObject &data);

    BackendClient &backend_;
    QString projectId_;
    QString sessionId_;
    QString activeSessionId_;
    QString activeTurnId_;
    bool running_ = false;
    bool autoApproveTurn_ = false;
    bool sessionAutoApprove_ = false;
    bool sessionFullAutoApprove_ = false;
    bool refreshQueued_ = false;
    bool replayingEvents_ = false;
    bool preserveScrollOnce_ = false;
    int modelCallsUsed_ = -1;
    int modelCallBudget_ = -1;
    QString composerSessionKey_;
    QHash<QString, QString> composerDrafts_;
    struct DraftAttachment { QString name; QString mime; QString path; QByteArray bytes; };
    QVector<DraftAttachment> stagedAttachments_;
    QHash<QString, QVector<DraftAttachment>> attachmentDrafts_;
    QHash<QString, int> approvalDrafts_;
    QHash<QString, QJsonObject> providerProfiles_;
    QSet<QString> collapsedProjects_;
    QHash<QString,QString> replyTexts_;
    QString currentProjectName_;
    QJsonObject pending_;
    struct TurnDisplay {
        QString id;
        QString prompt;
        QString status;
        QString reason;
        QVector<QString> itemIds;
        QString routeName;
        QStringList decisions;
        QString startedAt, finishedAt;
    };
    QJsonArray messages_;
    QJsonArray jobs_;
    QHash<QString, QProcess *> jobViewers_;
    QVector<TurnDisplay> turns_;
    QHash<QString, int> turnIndices_;
    QSet<QString> expandedTurns_;
    QHash<QString, QString> activityTexts_;
    QHash<QString, QJsonObject> activityDetails_;
    QHash<QString, QJsonObject> activeTasks_;
    QComboBox *providerCombo_ = nullptr;
    QComboBox *approvalMode_ = nullptr;
    QTreeWidget *navigation_ = nullptr;
    QListWidget *files_ = nullptr;
    QListWidget *schedules_ = nullptr;
    ConversationView *chat_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    QWidget *sidebar_ = nullptr;
    QWidget *welcome_ = nullptr;
    QTabWidget *tabs_ = nullptr;
    QLineEdit *search_ = nullptr;
    QLabel *projectCrumb_ = nullptr;
    QLabel *welcomeTitle_ = nullptr;
    QLabel *welcomeText_ = nullptr;
    QWidget *suggestions_ = nullptr;
    QPushButton *setupButton_ = nullptr;
    QPushButton *expandSidebar_ = nullptr;
    QPushButton *modelSettingsButton_ = nullptr;
    QScrollArea *attachmentScroll_ = nullptr;
    class AttachmentComposer;
    AttachmentComposer *composer_ = nullptr;
    QWidget *attachmentStrip_ = nullptr;
    QLabel *attachmentWarning_ = nullptr;
    QPushButton *attachButton_ = nullptr;
    QPushButton *screenshotButton_ = nullptr;
    QPlainTextEdit *review_ = nullptr;
    QLabel *usage_ = nullptr;
    QLabel *taskCount_ = nullptr;
    QLabel *modelCallCount_ = nullptr;
    QLabel *keyStatus_ = nullptr;
    QLabel *reviewTitle_ = nullptr;
    QLabel *conversationTitle_ = nullptr;
    QLabel *approvalScopeHint_ = nullptr;
    QComboBox *answerBox_ = nullptr;
    QWidget *reviewPanel_ = nullptr;
    QTimer *renderTimer_ = nullptr;
    QLabel *composerHint_ = nullptr;
    QTimer *modelCallTimer_ = nullptr;
    QPushButton *sendButton_ = nullptr;
    QPushButton *cancelButton_ = nullptr;
    QPushButton *approveButton_ = nullptr;
    QPushButton *approveTurnButton_ = nullptr;
    QPushButton *approveSessionButton_ = nullptr;
    QPushButton *approveAllSessionButton_ = nullptr;
    QPushButton *rejectButton_ = nullptr;
};
