#include "cells.hpp"
#include "mouse.hpp"
#include "screen.hpp"
#include "selection.hpp"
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
    const auto [start, stop] = cells::columnRange(input, 2, 3);
    check(start == 2 && stop == input.size(), "include both wide glyphs touched at half cells");
    const auto [a, b] = cells::columnRange(input, 0, 0);
    check(a == 0 && b == accent.size(), "column range keeps combining marks");
}

void testMouseReports() {
    const auto press = sgrMouse("[<0;22;12M");
    const auto release = sgrMouse("[<0;1;1m");
    const auto drag = sgrMouse("[<32;125;21M");
    const auto up = sgrMouse("[<64;6;27M");
    const auto down = sgrMouse("[<65;6;27M");
    const auto right = sgrMouse("[<2;9;7M");
    check(press && press->type == Pointer::Press && press->x == 21 && press->y == 11,
          "convert terminal mouse coordinates to screen cells");
    check(drag && drag->type == Pointer::Move && release && release->type == Pointer::Release &&
          release->x == 0 && release->y == 0, "SGR mouse drag and release");
    check(up && down && up->type == Pointer::Wheel && up->steps == -1 && down->steps == 1,
          "decode both wheel directions");
    check(right && right->type == Pointer::Copy && !sgrMouse("[<2;9;7m") &&
          !sgrMouse("[<0;4;0M") && !sgrMouse("[<32;5;M") && !sgrMouse("[A"), "ignore invalid reports");
}

void testSelection() {
    const QStringList rows{
        "\x1b[31m侧│甲\x1b[32m👩‍💻后   ", "栏│         ", "栏│  乙!    "
    };
    check(!Selection{}.active() && selectedText(rows, {}).isEmpty(), "no selection by default");
    const Selection span{4, 0, 5, 2, 3, 11};
    const QString expected = "甲👩‍💻后\n\n  乙";
    check(selectedText(rows, span) == expected && selectedText(rows, {5, 2, 4, 0, 3, 11}) == expected,
          "reverse drag, empty rows, indentation, trailing padding and clipped sidebar");
    check(selectedText(rows, {6, 0, 6, 0, 3, 11}) == "👩‍💻", "one cell selects full emoji");
    const Selection reverse{5, 0, 4, 0, 3, 11};
    check(selectedText(rows, reverse) == "甲👩‍💻", "single row reverse drag crosses SGR boundaries");
    for (bool light : {false, true}) {
        auto marked = rows;
        highlightSelection(marked, reverse, light, true);
        check(marked[0].contains("甲👩‍💻") && marked[0].contains("\x1b[32m后") &&
              cells::clean(marked.join('\n')) == cells::clean(rows.join('\n')) && marked[1] == rows[1],
              "highlight preserves text and restores the style after the selection");
        check(selectedText(marked, span) == expected, "copy highlighted rows without ANSI");
    }
    QStringList monochrome{"abc"};
    highlightSelection(monochrome, {1, 0, 1, 0, 0, 2}, false, false);
    check(monochrome[0].contains("7mb\x1b[0mc") && cells::clean(monochrome[0]) == "abc",
          "monochrome reverse video stops at selection end");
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
    for (const auto &hit : frame.hits)
        check(hit.x >= 0 && hit.width > 0 && hit.x + hit.width <= frame.columns && hit.y >= 0 && hit.y < height,
              "hit area inside frame");
    check(frame.hitAt(-1, 0).action == Action::None && frame.hitAt(frame.columns, height - 1).action == Action::None,
          "ignore clicks outside the viewport");
    return frame;
}

int rowWith(const Frame &frame, const QString &needle) {
    for (int y = 0; y < frame.rows.size(); ++y)
        if (cells::clean(frame.rows.at(y)).contains(needle)) return y;
    return -1;
}

void testLayout(int columns, int height) {
    View view;
    const auto empty = checkedFrame(view, columns, height);
    const int body = empty.rail ? empty.rail + 1 : 0;
    check(empty.cursorX >= 0, "editor focused on launch");
    check(empty.hitAt(1, empty.rail ? 1 : 0).action == Action::Navigation &&
          empty.hitAt(body + 1, height - 2).action == Action::Models, "navigation and model picker targets");
    if (empty.rail) check(empty.hitAt(empty.rail - 1, height - 1).action == Action::NewChat, "sidebar new chat");
    view.input = "中文👩‍💻";
    view.cursor = int(view.input.size());
    const auto typed = checkedFrame(view, columns, height);
    check(typed.cursorX == empty.cursorX + 6, "editor cursor uses cells");
    view.input = view.input.repeated(50) + "\n尾行";
    view.cursor = int(view.input.size());
    const auto longText = checkedFrame(view, columns, height);
    check(longText.cursorX == empty.cursorX + 4 && longText.rows.value(longText.cursorY).contains("尾行"),
          "wrapped editor scrolls to caret");
    const auto editor = longText.hitAt(longText.cursorX, longText.cursorY);
    check(editor.action == Action::Editor && editor.value == "尾行" && editor.index == view.input.lastIndexOf("尾行"),
          "editor target has the original UTF-16 offset after wraps and newline");
    for (const auto &hit : longText.hits)
        if (hit.action == Action::Editor)
            check(view.input.mid(hit.index, hit.value.size()) == hit.value, "each editor hit maps to the draft");

    for (int i = 0; i < 75; ++i)
        view.entries.append(Entry{QString("聊天%1").arg(i), "p", QString::number(i), {}, "项目", "/demo"});
    view.nav = true;
    view.navIndex = 74;
    const auto nav = checkedFrame(view, columns, height);
    check(nav.cursorX == -1 && nav.rows.join('\n').contains("聊天74"), "navigation scrolls to selection");
    check(nav.hitAt(body + 2, 0).action == Action::Back, "navigation return target");
    view.navTop = 6;
    const auto scrolled = checkedFrame(view, columns, height);
    const auto entry = scrolled.hitAt(1, 2);
    check(scrolled.navStart == 6 && entry.action == Action::Entry && entry.index == 6 && entry.value == "6",
          "wheel navigation updates hit targets independently of selection");
    view.navTop = 10000;
    const auto bottom = checkedFrame(view, columns, height);
    check(bottom.navStart + bottom.navSpace == view.entries.size() &&
          bottom.hitAt(1, height - 2).index == 74, "clamp wheel navigation at bottom");
    view.navTop = -1;
    view.navIndex = 0;
    view.filter = "聊天38";
    const auto filtered = checkedFrame(view, columns, height);
    check(view.navigation() == QVector<int>{38} && filtered.rows.at(2).contains("聊天38") && filtered.hitAt(1, 2).index == 38,
          "navigation filters preserve entry indices");
    view.nav = false;
    view.filter.clear();
    view.input = "/mo";
    view.cursor = 3;
    const auto suggestions = checkedFrame(view, columns, height);
    const auto command = suggestions.hitAt(body + 3, rowWith(suggestions, "/models"));
    check(command.action == Action::Completion && command.value == "/models", "matching slash command");
    view.page = Page::Models;
    for (int i = 0; i < 75; ++i)
        view.models.append(Model{"模型", QString("id%1").arg(i), QString("M%1").arg(i), "文本"});
    view.modelIndex = 74;
    const auto models = checkedFrame(view, columns, height);
    const int y = rowWith(models, "M74");
    const auto choice = models.hitAt(body + 3, y);
    check(choice.action == Action::Model && choice.value == "id74" && choice.index == 74 &&
          models.hitAt(body + 1, 0).action == Action::Back, "model selection follows scrolled list");
    auto selection = models.selectionAt(body, y - 1);
    selection.x2 = models.columns - 1;
    selection.y2 = y;
    const auto text = selectedText(models.rows, selection);
    check(text.contains("M73") && text.contains("M74") && !text.contains("聊天") && !text.contains("│"),
          "select across model rows without sidebar entries");
    if (models.rail) {
        auto sidebar = models.selectionAt(0, y);
        sidebar.x2 = models.columns - 1;
        const auto sideText = selectedText(models.rows, sidebar);
        check(sideText.contains("聊天") && !sideText.contains("M74"), "sidebar selection excludes model pane");
    }
    view.page = Page::Chat;
    view.active = true;
    view.pending = {{"name", "run_command"}, {"command", "echo demo"}, {"confirmationStep", 2}, {"confirmationTotal", 3}};
    const auto approval = checkedFrame(view, columns, height);
    check(approval.cursorX == -1 && view.suggestions().isEmpty() && approval.rows.join('\n').contains("2/3"),
          "approval suppresses command suggestions and shows confirmation step");
    view.pending = {{"name", "ask_user"}, {"target", "继续吗？"}};
    check(checkedFrame(view, columns, height).cursorX >= 0, "question restores editor");
}

void testLogicalCopy() {
    View view;
    const QString code = "  echo " + QString(96, 'x') + "  中文 👩‍💻\n  echo 命令二";
    view.messages = {QJsonObject{{"role","assistant"},{"content","~~~sh\n" + code + "\n~~~"}}};
    const auto screen = checkedFrame(view,96,26);
    const int top = rowWith(screen,"echo x"), bottom = rowWith(screen,"echo 命令二");
    check(top > 0 && bottom > top+1,"long command on several screen rows");
    auto sel = screen.selectionAt(screen.rail+1,top);
    sel.x2 = screen.columns-1;
    sel.y2 = bottom;
    check(selectedText(screen.rows,sel,screen.sources) == code,"copy indentation without soft breaks or UI markers");
    std::swap(sel.x1,sel.x2);
    std::swap(sel.y1,sel.y2);
    check(selectedText(screen.rows,sel,screen.sources) == code,"reverse copy across wrapped code");
    auto sidebar = screen.selectionAt(0,top);
    sidebar.x2 = screen.columns-1;
    sidebar.y2 = bottom;
    check(!selectedText(screen.rows,sidebar,screen.sources).contains("echo"), "sidebar drag never copies commands");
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
    check(delta.contains("abcd") && !delta.contains("\x1b[2J") && cells::width(cells::clean(delta)) == first.columns,
          "update editor without repainting header");
    check(checkedFrame(view, 81, 24).changes(first).contains("\x1b[2J"), "resize triggers full paint");
}

void testStepGroups() {
    View view;
    view.messages = {
        QJsonObject{{"role", "user"}, {"content", "任务一"}},
        QJsonObject{{"role", "tool"}, {"content", "detail-A"}},
        QJsonObject{{"role", "assistant"}, {"content", "答一"}},
        QJsonObject{{"role", "user"}, {"content", "任务二"}},
        QJsonObject{{"role", "tool"}, {"content", "detail-B"}},
        QJsonObject{{"role", "assistant"}, {"content", "答二"}}
    };
    const auto screen = [&]() { return checkedFrame(view, 80, 24); };
    const auto initial = screen();
    QVector<Hit> groups;
    for (int y = 2; y < initial.rows.size(); ++y) {
        const auto hit = initial.hitAt(3, y);
        if (hit.action == Action::Steps) groups.append(hit);
    }
    check(groups.size() == 2 && groups[0].index != groups[1].index, "tool groups have distinct targets");
    view.toggleSteps(groups[1].index, groups[1].y - 2);
    const auto second = screen();
    check(rowWith(second, "detail-A") < 0 && rowWith(second, "detail-B") >= 0, "open only second tool group");
    view.toggleSteps();
    const auto all = screen();
    check(rowWith(all, "detail-A") >= 0 && rowWith(all, "detail-B") >= 0, "expand all clears overrides");
    view.toggleSteps(groups[0].index, groups[0].y - 2);
    const auto exceptFirst = screen();
    check(rowWith(exceptFirst, "detail-A") < 0 && rowWith(exceptFirst, "detail-B") >= 0, "collapse one of many");
    view.toggleSteps();
    view.messages[0] = QJsonObject{{"role", "user"}, {"content", QString(2000, 'x')}};
    view.messages[1] = QJsonObject{{"role", "tool"}, {"content", QString(3000, 'y')}};
    const auto before = screen();
    const auto target = before.hitAt(3, rowWith(before, "工具 ×"));
    check(target.action == Action::Steps && target.index == groups[0].index, "first summary visible before expansion");
    view.toggleSteps(target.index, target.y - 2);
    const auto after = screen();
    const auto anchored = after.hitAt(3, target.y);
    check(anchored.action == Action::Steps && anchored.index == target.index && view.scroll > 0 &&
          after.hitAt(after.columns - 1, 1).action == Action::Latest, "long result keeps clicked summary anchored");
    view.toggleSteps(anchored.index, anchored.y - 2);
    const auto folded = screen();
    check(view.scroll == 0 && folded.hitAt(3, target.y).index == target.index, "collapse restores chat position");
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
    testMouseReports();
    testSelection();
    testLayout(34, 10);
    testLayout(80, 24);
    testLayout(136, 40);
    testTranscript();
    testLogicalCopy();
    testStepGroups();
    testChanges();
    testLiveUpdates();
    return 0;
}
