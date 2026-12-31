#include <workbench/gateway.hpp>
#include <workbench/model_catalog.hpp>
#include <workbench/store.hpp>
#include <workbench/workbench.hpp>
#include <workbench/workflow.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

static void check(bool ok, const char *message) {
    if (!ok) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QJsonArray catalog = wb::modelCatalog();
    check(catalog.size() >= 12, "curated model catalog");
    bool hasVideo = false, hasImage = false;
    for (const auto &value : catalog) {
        const auto item = value.toObject();
        check(item.value("credentialRef") == "zhizengzeng:default", "shared catalog key slot");
        hasVideo |= item.value("modalities").toArray().contains("video");
        hasImage |= item.value("modalities").toArray().contains("image");
    }
    check(hasVideo && hasImage, "multimodal categories");

    QTemporaryDir temp;
    check(temp.isValid(), "temporary data directory");
    check(QDir().mkpath(temp.filePath("project")), "project directory");
    wb::Workbench core;
    check(core.open(temp.filePath("data")), "open workbench");
    const QString project = core.addProject(temp.filePath("project"), "sample");
    check(!core.saveGlobalWorkflow(wb::directWorkflow(),0).isEmpty(), "use direct workflow for scripted provider");
    wb::Provider imageProvider{{}, "Vision", "openai", "https://api.zhizengzeng.com/v1",
                               "deepseek-v4-flash-vision-exp", {}, "zhizengzeng", "zhizengzeng:default", {"text", "image"}};
    const QString first = core.saveProvider(imageProvider);
    imageProvider.id.clear(); imageProvider.name = "Second"; imageProvider.model = "gpt-5.4";
    const QString second = core.saveProvider(imageProvider);
    check(!first.isEmpty() && !second.isEmpty(), "save two models");
    core.setTemporaryKey(first, "shared-test-key");
    check(core.keySource(second) == "session", "models share one configured key");
    const QString session = core.addSession(project, "attachments", first);
    const QString otherSession = core.addSession(project, "other", second);
    check(!session.isEmpty() && !otherSession.isEmpty(), "create sessions");
    const QJsonObject uploaded = core.importAttachment(session, "shot.png", "fake-png-test", "image/png");
    check(!uploaded.value("id").toString().isEmpty(), "persist image attachment");
    wb::Store store;
    check(store.open(temp.filePath("data"), false), "open second store");
    check(store.attachment(session, uploaded.value("id").toString()).value("name") == "shot.png", "attachment metadata");
    check(store.attachment(otherSession, uploaded.value("id").toString()).isEmpty(), "session ownership");
    check(store.attachmentBytes(session, uploaded.value("id").toString()) == "fake-png-test", "attachment bytes");
    const qint64 messageId = store.appendMessage(session, "user", "see image", {{"attachments", QJsonArray{uploaded}}});
    check(messageId > 0, "save attachment in conversation");
    const QString branch = store.branchSession(session, "branch", messageId);
    check(!branch.isEmpty(), "branch conversation with attachment");
    const QJsonObject branchedFile = store.messages(branch).first().meta.value("attachments").toArray().first().toObject();
    check(branchedFile.value("id") != uploaded.value("id")
          && store.attachmentBytes(branch, branchedFile.value("id").toString()) == "fake-png-test",
          "branch has independent attachment copy");

    wb::Message image;
    image.role = "user"; image.content = "describe";
    image.meta.insert("attachment_payloads", QJsonArray{QJsonObject{{"kind", "image"}, {"name", "shot.png"},
                                                              {"mime", "image/png"}, {"data", "YWJj"}}});
    const auto request = wb::Gateway::build(core.provider(first), "system", {image}, "key", false);
    const QJsonArray parts = request.body.value("messages").toArray().last().toObject().value("content").toArray();
    check(parts.size() == 2 && parts.at(1).toObject().value("image_url").toObject().value("url") == "data:image/png;base64,YWJj",
          "OpenAI compatible image block");
    wb::Provider kimi = core.provider(second); kimi.model = "kimi-k2.6"; kimi.modalities = {"text", "image", "video"};
    image.meta.insert("attachment_payloads", QJsonArray{QJsonObject{{"kind", "video"}, {"name", "clip.mp4"},
                                                              {"mime", "video/mp4"}, {"data", "YWJj"}}});
    const auto video = wb::Gateway::build(kimi, "system", {image}, "key", false);
    check(video.body.value("messages").toArray().last().toObject().value("content").toArray().at(1).toObject().value("type") == "video_url",
          "Kimi video content block");

    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "mock model server");
    QByteArray received;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &received]() {
            received += socket->readAll();
            if (socket->property("answered").toBool()) return;
            const int split = received.indexOf("\r\n\r\n");
            if (split < 0) return;
            int size = 0;
            for (const QByteArray &line : received.left(split).split('\n'))
                if (line.toLower().startsWith("content-length:")) size = line.mid(line.indexOf(':') + 1).trimmed().toInt();
            if (received.size() < split + 4 + size) return;
            socket->setProperty("answered", true);
            const QByteArray body = "data: {\"choices\":[{\"delta\":{\"content\":\"done\"}}]}\n\ndata: [DONE]\n\n";
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            socket->flush(); socket->disconnectFromHost();
        });
    });
    wb::Provider local{{}, "Mock vision", "openai",
                       QString("http://127.0.0.1:%1/v1").arg(server.serverPort()), "mock-vision", {},
                       "direct", "mock-vision", {"text", "image"}};
    const QString localProvider = core.saveProvider(local);
    const QString localSession = core.addSession(project, "mock", localProvider);
    const QJsonObject localImage = core.importAttachment(localSession, "image.png", "abc", "image/png");
    QEventLoop loop;
    QTimer timeout; timeout.setSingleShot(true); timeout.setInterval(5000);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    bool completed = false;
    QObject::connect(&core, &wb::Workbench::turnFinished, &loop,
                     [&](bool success, const QString &) { completed = success; loop.quit(); });
    check(core.start(localSession, "inspect", localProvider, false,
                     QJsonArray{localImage.value("id")}), "start turn with image attachment");
    timeout.start(); loop.exec();
    check(completed, "attachment turn completed");
    const int split = received.indexOf("\r\n\r\n");
    const QJsonArray sentMessages = QJsonDocument::fromJson(received.mid(split + 4)).object().value("messages").toArray();
    check(sentMessages.last().toObject().value("content").toArray().at(1).toObject()
              .value("image_url").toObject().value("url") == "data:image/png;base64,YWJj",
          "stored attachment reached model request");
    check(core.messages(localSession).first().meta.value("attachments").toArray().size() == 1,
          "attachment persisted with conversation");
    return 0;
}
