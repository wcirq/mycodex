#include "cells.hpp"
#include "screen.hpp"
#include "transcript.hpp"

#include <QCoreApplication>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace tui;

void check(bool condition, const char *message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

void testCells() {
    const QString emoji = QStringLiteral("👩‍💻");
    const QString accent = QStringLiteral("e\u0301");
    check(cells::width("中文，Ａ") == 8 && cells::width("·│…↑↓") == 5, "CJK and UI symbol widths");
    check(cells::width(emoji + accent + "🇨🇳") == 5, "ZWJ, combining accent and flag widths");
    check(cells::fit("甲乙丙", 4, true) == "甲… ", "elide without splitting a wide glyph");
    check(cells::wrap("中" + accent + emoji + "\n\n", 3) == QStringList{"中" + accent, emoji, "", ""},
          "preserve graphemes and empty lines");
    check(cells::wrap({}, 3) == QStringList{""}, "empty editor still has a line");
    check(cells::clean("A\x1b[31mB\x1b[0m\x1b]0;hidden\x07\r\n\tC\rD") == "AB\n    C\nD",
          "strip terminal controls and normalize whitespace");
    check(cells::clean(QString(1, QChar(0xd800))) == QString(1, QChar::ReplacementCharacter),
          "replace an unpaired surrogate");
    const auto input = accent + emoji + "中";
    const int end = int(accent.size() + emoji.size());
    check(cells::next(input, 0) == 2 && cells::next(input, 2) == end &&
          cells::previous(input, end) == 2 && cells::previous(input, 2) == 0, "move by whole graphemes");
}

Frame checkedFrame(View &view, int columns, int height) {
    const auto frame = render(view, columns, height);
    check(frame.rows.size() == height && frame.columns == columns - 1, "reserve terminal last column");
    for (int i = 0; i < height; ++i) {
        const auto row = cells::clean(frame.rows.at(i));
        if (row.contains('\n') || cells::width(row) != frame.columns) {
            std::fprintf(stderr, "%dx%d row %d has %d cells: %s\n", columns, height, i,
                         cells::width(row), qPrintable(row));
            std::exit(1);
        }
    }
    check((frame.cursorX == -1 && frame.cursorY == -1) ||
          (frame.cursorX >= 0 && frame.cursorX < frame.columns && frame.cursorY >= 0 && frame.cursorY < height),
          "cursor hidden or within viewport");
    return frame;
}

void testLayout(int columns, int height) {
    View view;
    const auto empty = checkedFrame(view, columns, height);
    check(empty.cursorX >= 0, "editor focused on launch");
    view.input = "中文👩‍💻";
    view.cursor = int(view.input.size());
    const auto typed = checkedFrame(view, columns, height);
    check(typed.cursorX == empty.cursorX + 6, "editor cursor uses cells");
    view.input = view.input.repeated(50) + "\n尾行";
    view.cursor = int(view.input.size());
    const auto longText = checkedFrame(view, columns, height);
    check(longText.cursorX == empty.cursorX + 4 && longText.rows.value(longText.cursorY).contains("尾行"),
          "wrapped editor scrolls to caret");

    for (int i = 0; i < 75; ++i)
        view.entries.append(Entry{QString("聊天%1").arg(i), "p", QString::number(i), {}, "项目", "/demo"});
    view.nav = true;
    view.navIndex = 74;
    const auto nav = checkedFrame(view, columns, height);
    check(nav.cursorX == -1 && nav.rows.join('\n').contains("聊天74"), "navigation scrolls to selection");
    view.navIndex = 0;
    view.filter = "聊天38";
    check(view.navigation() == QVector<int>{38} && checkedFrame(view, columns, height).rows.join('\n').contains("聊天38"),
          "navigation filters preserve entry indices");
    view.nav = false;
    view.input = "/mo";
    view.cursor = 3;
    check(checkedFrame(view, columns, height).rows.join('\n').contains("/models"), "matching slash command");
    view.active = true;
    view.pending = {{"name", "run_command"}, {"command", "echo demo"}, {"confirmationStep", 2}, {"confirmationTotal", 3}};
    const auto approval = checkedFrame(view, columns, height);
    check(approval.cursorX == -1 && view.suggestions().isEmpty() && approval.rows.join('\n').contains("2/3"),
          "approval suppresses command suggestions and shows confirmation step");
    view.pending = {{"name", "ask_user"}, {"target", "继续吗？"}};
    check(checkedFrame(view, columns, height).cursorX >= 0, "question restores editor");
}

void testTranscript() {
    const QJsonArray messages{
        QJsonObject{{"role", "user"}, {"content", "检查文件"}},
        QJsonObject{{"role", "assistant"}, {"content", "internal"}, {"meta", QJsonObject{{"workflow_internal", true}}}},
        QJsonObject{{"role", "tool"}, {"content", "错误：tool-detail"}, {"meta", QJsonObject{{"name", "read_file"}}}},
        QJsonObject{{"role", "assistant"}, {"content", "# 检查结果\n~~~cpp\nint x;\n~~~"}}
    };
    for (bool expanded : {false, true}) {
        QStringList text;
        bool code = false;
        for (const auto &line : chatLines(messages, {}, 40, expanded)) {
            text << line.text;
            if (line.tone == Tone::Code && line.text.contains("int x;")) code = true;
        }
        const auto output = text.join('\n');
        check(output.contains("tool-detail") == expanded && output.contains("read_file") == expanded,
              "toggle tool details");
        check(output.contains("失败") && !output.contains("internal"), "keep failure summary and hide internal steps");
        check(code && text.contains("检查结果"), "render headings and fenced code");
    }
}

void testChanges() {
    View view;
    view.color = false;
    view.input = "abc";
    const auto first = checkedFrame(view, 80, 24);
    check(first.changes({}).contains("\x1b[2J") && first.changes(first).isEmpty(), "first paint and idle frame");
    view.cursor = 1;
    const auto moved = checkedFrame(view, 80, 24);
    const auto move = moved.changes(first);
    check(!move.isEmpty() && cells::clean(move).isEmpty(), "cursor-only update writes no row text");
    view.input = "abcd";
    const auto delta = checkedFrame(view, 80, 24).changes(moved);
    check(delta.contains("abcd") && !delta.contains("\x1b[2J") && !delta.contains("Workbench"),
          "update editor without repainting header");
    check(checkedFrame(view, 81, 24).changes(first).contains("\x1b[2J"), "resize triggers full paint");
}

void testLiveUpdates() {
    View view;
    view.messages = {QJsonObject{{"role","user"},{"content","已有消息"}},
                     QJsonObject{{"role","tool"},{"content","工具详情"}}};
    view.live = "正在生成第一段";
    const auto screen = [&]() { return checkedFrame(view,80,24).rows.join('\n'); };
    check(screen().contains("已有消息") && screen().contains(view.live) && !screen().contains("工具详情"),
          "keep collapsed history during streaming");
    view.live += "与第二段";
    view.expanded = true;
    check(screen().contains(view.live) && screen().contains("工具详情"), "reflow history on expansion");
    view.live.clear();
    view.messages[0] = QJsonObject{{"role","user"},{"content","切换后的会话"}};
    check(screen().contains("切换后的会话") && !screen().contains("已有消息") && !screen().contains("第二段"),
          "discard old message layout and stream");
    view.pending = {{"name","run_command"},{"command",QString(1400,'a')+"命令尾部"}};
    check(!screen().contains("命令尾部"), "command begins at top");
    view.scroll = 10000;
    check(screen().contains("命令尾部") && screen().contains("0 拒绝"), "long command scrolls with fixed controls");
    check(commands("/flow").first().name == "/flow", "exact command precedes its subcommands");
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    testCells();
    testLayout(34, 10);
    testLayout(80, 24);
    testLayout(136, 40);
    testTranscript();
    testChanges();
    testLiveUpdates();
    return 0;
}
