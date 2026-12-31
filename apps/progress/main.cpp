#include "../desktop/theme.hpp"

#include <rpc_client.hpp>

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace {

QString statusText(const QString &status) {
    if (status == "starting") return QStringLiteral("正在启动");
    if (status == "running") return QStringLiteral("正在运行");
    if (status == "completed") return QStringLiteral("已完成");
    if (status == "failed") return QStringLiteral("执行失败");
    if (status == "cancelled") return QStringLiteral("已取消");
    if (status == "timed_out") return QStringLiteral("执行超时");
    if (status == "interrupted") return QStringLiteral("已中断");
    return QStringLiteral("等待状态");
}

bool isRunning(const QString &status) {
    return status == "starting" || status == "running";
}

class ProgressWindow final : public QWidget {
public:
    ProgressWindow(RpcClient &client, QString jobId)
        : client_(client), jobId_(std::move(jobId)) {
        setWindowTitle(QStringLiteral("后台任务进度 · 编程工作台"));
        resize(740, 490);
        setMinimumSize(460, 310);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(22, 20, 22, 18);
        layout->setSpacing(12);

        title_ = new QLabel(QStringLiteral("正在加载任务…"), this);
        title_->setTextFormat(Qt::PlainText);
        QFont titleFont = title_->font();
        titleFont.setPointSize(qMax(13, titleFont.pointSize() + 3));
        titleFont.setBold(true);
        title_->setFont(titleFont);
        title_->setWordWrap(true);
        layout->addWidget(title_);

        status_ = new QLabel(this);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        layout->addWidget(status_);

        progress_ = new QProgressBar(this);
        progress_->setTextVisible(true);
        progress_->setRange(0, 0);
        layout->addWidget(progress_);

        stage_ = new QLabel(this);
        stage_->setTextFormat(Qt::PlainText);
        stage_->setWordWrap(true);
        layout->addWidget(stage_);

        detail_ = new QLabel(this);
        detail_->setTextFormat(Qt::PlainText);
        detail_->setWordWrap(true);
        detail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(detail_);

        auto *logLabel = new QLabel(QStringLiteral("详细输出"), this);
        layout->addWidget(logLabel);
        log_ = new QPlainTextEdit(this);
        log_->setReadOnly(true);
        log_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        QFont logFont = log_->font();
        logFont.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                             QStringLiteral("Noto Sans Mono CJK SC"), QStringLiteral("monospace")});
        log_->setFont(logFont);
        layout->addWidget(log_, 1);

        auto *actions = new QHBoxLayout;
        note_ = new QLabel(QStringLiteral("关闭此窗口不会取消后台任务。"), this);
        note_->setWordWrap(true);
        actions->addWidget(note_, 1);
        cancel_ = new QPushButton(QStringLiteral("取消任务"), this);
        cancel_->setEnabled(false);
        actions->addWidget(cancel_);
        auto *close = new QPushButton(QStringLiteral("关闭窗口"), this);
        actions->addWidget(close);
        layout->addLayout(actions);

        connect(close, &QPushButton::clicked, this, &QWidget::close);
        connect(cancel_, &QPushButton::clicked, this, [this]() { cancelJob(); });
        connect(&client_, &RpcClient::eventReceived, this,
                [this](const QString &name, const QJsonObject &data) {
            if (name != "jobUpdated") return;
            const QJsonObject job = data.value("job").isObject() ? data.value("job").toObject() : data;
            if (job.value("jobId").toString() == jobId_) refresh();
        });
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
                [this](bool dark) { applyTheme(dark); });
        applyTheme(ThemeManager::instance().dark());

        timer_.setInterval(1500);
        connect(&timer_, &QTimer::timeout, this, [this]() { refresh(); });
        timer_.start();
        QTimer::singleShot(0, this, [this]() { refresh(); });
    }

private:
    void applyTheme(bool dark) {
        const QString background = dark ? "#17191d" : "#f7f8fa";
        const QString text = dark ? "#f0f1f3" : "#20242b";
        const QString subdued = dark ? "#b5bbc5" : "#566170";
        const QString surface = dark ? "#24262c" : "#ffffff";
        const QString border = dark ? "#434954" : "#cbd3de";
        const QString button = dark ? "#30333b" : "#e9edf3";
        const QString hover = dark ? "#3c4452" : "#dbe5f3";
        setStyleSheet(QStringLiteral(
            "QWidget { background:%1; color:%2; }"
            "QLabel { background:transparent; color:%2; }"
            "QPlainTextEdit { background:%4; color:%2; border:1px solid %5; border-radius:8px; padding:9px;"
            "selection-background-color:#315b9d; selection-color:#ffffff; }"
            "QPushButton { background:%6; color:%2; border:1px solid %5; border-radius:7px; padding:7px 12px; }"
            "QPushButton:hover { background:%7; color:%2; }"
            "QPushButton:disabled { color:%3; }"
            "QProgressBar { background:%4; color:%2; border:1px solid %5; border-radius:6px; text-align:center; min-height:22px; }"
            "QProgressBar::chunk { background:%8; border-radius:5px; }")
                          .arg(background, text, subdued, surface, border, button, hover,
                               dark ? "#4a8bdf" : "#2f74c7"));
        note_->setStyleSheet(QStringLiteral("color:%1;").arg(subdued));
    }

    void refresh() {
        if (!client_.isConnected()) {
            timer_.stop();
            status_->setText(QStringLiteral("后端连接已断开；可从会话重新打开进度窗口。"));
            progress_->setRange(0, 100);
            progress_->setValue(0);
            cancel_->setEnabled(false);
            return;
        }
        const QJsonObject response = client_.call("job", {{"jobId", jobId_}});
        if (!response.value("ok").toBool()) {
            status_->setText(QStringLiteral("无法读取任务：") + response.value("error").toString());
            cancel_->setEnabled(false);
            return;
        }
        const QJsonObject job = response.value("result").toObject();
        if (job.isEmpty()) {
            status_->setText(QStringLiteral("任务记录不存在。"));
            cancel_->setEnabled(false);
            return;
        }
        const QString title = job.value("title").toString(QStringLiteral("后台任务"));
        title_->setText(title);
        setWindowTitle(title + QStringLiteral(" · 后台任务进度"));
        const QString state = job.value("status").toString();
        QString stateLine = statusText(state);
        if (job.value("percent").isDouble())
            stateLine += QStringLiteral(" · %1%").arg(job.value("percent").toDouble(), 0, 'f', 1);
        if (!job.value("finishedAt").toString().isEmpty())
            stateLine += QStringLiteral(" · 结束于 ") + job.value("finishedAt").toString();
        status_->setText(stateLine);
        if (job.value("percent").isDouble()) {
            progress_->setRange(0, 1000);
            progress_->setValue(qBound(0, qRound(job.value("percent").toDouble() * 10), 1000));
        } else if (isRunning(state)) {
            progress_->setRange(0, 0);
        } else {
            progress_->setRange(0, 100);
            progress_->setValue(state == "completed" ? 100 : 0);
        }
        stage_->setText(job.value("stage").toString());
        detail_->setText(job.value("detail").toString());
        const QString output = job.value("logTail").toString();
        if (log_->toPlainText() != output) {
            QScrollBar *scroll = log_->verticalScrollBar();
            const bool follow = scroll->value() >= scroll->maximum() - 3;
            const int previous = scroll->value();
            log_->setPlainText(output);
            scroll->setValue(follow ? scroll->maximum() : qMin(previous, scroll->maximum()));
        }
        cancel_->setEnabled(isRunning(state));
    }

    void cancelJob() {
        if (QMessageBox::question(this, QStringLiteral("取消后台任务"),
                                  QStringLiteral("确定要停止这个后台任务吗？关闭进度窗口不会停止任务。"),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        const QJsonObject response = client_.call("cancelJob", {{"jobId", jobId_}});
        if (!response.value("ok").toBool())
            QMessageBox::warning(this, QStringLiteral("取消失败"), response.value("error").toString());
        refresh();
    }

    RpcClient &client_;
    QString jobId_;
    QTimer timer_;
    QLabel *title_ = nullptr;
    QLabel *status_ = nullptr;
    QLabel *stage_ = nullptr;
    QLabel *detail_ = nullptr;
    QLabel *note_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QPlainTextEdit *log_ = nullptr;
    QPushButton *cancel_ = nullptr;
};

} // namespace

int main(int argc, char **argv) {
#ifdef Q_OS_WIN
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Workbench"));
    // Share the desktop appearance preference across the two frontend processes.
    QApplication::setApplicationName(QStringLiteral("Workbench Desktop"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Workbench background job progress viewer"));
    parser.addHelpOption();
    const QCommandLineOption socketOption(QStringLiteral("socket"), QStringLiteral("Backend socket name"),
                                          QStringLiteral("name"));
    const QCommandLineOption jobOption(QStringLiteral("job"), QStringLiteral("Background job ID"),
                                       QStringLiteral("jobId"));
    parser.addOption(socketOption);
    parser.addOption(jobOption);
    parser.process(app);
    const QString socket = parser.value(socketOption);
    const QString jobId = parser.value(jobOption);
    if (socket.isEmpty() || jobId.isEmpty()) {
        QTextStream(stderr) << QStringLiteral("Usage: workbench-progress --socket NAME --job JOBID\n");
        return 2;
    }

    RpcClient client;
    if (!client.connectTo(socket)) {
        QMessageBox::critical(nullptr, QStringLiteral("无法打开后台任务进度"), client.lastError());
        return 1;
    }
    ProgressWindow window(client, jobId);
    window.show();
    return app.exec();
}
