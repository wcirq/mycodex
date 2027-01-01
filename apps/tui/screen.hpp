#pragma once
#include "transcript.hpp"
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace tui {

struct Entry {
    QString title, projectId, sessionId, providerId, projectName, path;
    int activity = 0; // 0 idle, 1 running, 2 waiting
    bool project() const { return sessionId.isEmpty(); }
    QString key() const { return project() ? "project:" + projectId : sessionId; }
};

struct Model {
    QString name, id, model, modes;
    bool enabled = true;
    bool ready() const { return enabled && !model.isEmpty(); }
    QString label() const;
};

enum class Page { Chat, Models, Report };
struct Command { QString name, hint; };
QVector<Command> commands(const QString &input);

// Reuse wrapped history while the cursor moves or a new answer streams in.
struct ChatLayout {
    QJsonArray messages;
    QVector<Line> lines;
    int columns = 0;
    bool expanded = false;
};

struct View {
    QVector<Entry> entries;
    QVector<Model> models;
    QJsonArray messages;
    ChatLayout history;
    QJsonObject pending;
    QVector<Line> report;
    QString reportTitle, input, live, status, filter, provider, runningProvider;
    qint64 tokensIn = 0, tokensOut = 0;
    bool usageComplete = true;
    int current = -1, navIndex = 0, modelIndex = 0, commandIndex = 0, cursor = 0;
    int scroll = 0, pageRows = 1, calls = 0, approval = 0;
    bool active = false, nav = false, sidebar = true, light = false, color = true;
    bool expanded = false, error = false, dismissSuggestions = false;
    Page page = Page::Chat;
    Entry selected() const { return entries.value(current); }
    bool reviewing() const { return !pending.value("name").toString().isEmpty(); }
    bool question() const { return pending.value("name") == "ask_user"; }
    QVector<int> navigation() const;
    QVector<Command> suggestions() const;
};

struct Frame {
    QStringList rows;
    int columns = 0, cursorX = -1, cursorY = -1;
    QString changes(const Frame &previous) const;
};

// Render only the provided state. Never call the backend or touch the console here.
Frame render(View &view, int columns, int rows);

} // namespace tui
