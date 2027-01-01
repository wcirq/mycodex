#include "screen.hpp"
#include "cells.hpp"
#include <QDir>
#include <algorithm>

namespace tui {
QString Model::label() const {
    if (model.isEmpty() || name.contains(model, Qt::CaseInsensitive)) return name;
    return name.isEmpty() ? model : name + " · " + model;
}

QVector<Command> commands(const QString &input) {
    static const QVector<Command> all{
        {"/new", "新建对话  Ctrl+N"}, {"/models", "切换模型  Ctrl+P"},
        {"/project ", "添加项目目录"}, {"/flow", "查看工作流"},
        {"/flow tools", "智能体与工具"}, {"/flow trace", "最近一轮的实际路径"},
        {"/capabilities", "查看能力配置"}, {"/steps", "展开或折叠处理过程"},
        {"/theme", "切换深浅主题"}, {"/approval ", "会话授权  off / on / all"},
        {"/stop", "停止当前任务"}, {"/help", "快捷键与命令  F1"}, {"/quit", "退出工作台"}
    };
    QVector<Command> found;
    if (!input.startsWith('/') || input.contains('\n')) return found;
    for (const auto &item : all)
        if (item.name.startsWith(input)) found.append(item);
    if (found.size() == 1 && found.first().name == input) found.clear();
    return found;
}
QVector<Command> View::suggestions() const {
    return nav || page != Page::Chat || reviewing() || dismissSuggestions ? QVector<Command>{} : commands(input);
}

void View::toggleSteps(int group, int row) {
    anchorGroup = group;
    anchorRow = row;
    if (group < 0) {
        expanded = !expanded;
        toggled.clear();
    } else if (!toggled.remove(group)) toggled.insert(group);
}

QVector<int> View::navigation() const {
    QVector<int> matches;
    const auto find = QDir::fromNativeSeparators(filter.trimmed());
    for (int i = 0; i < entries.size(); ++i) {
        const auto &e = entries.at(i);
        if (find.isEmpty() || e.title.contains(find, Qt::CaseInsensitive)
            || e.projectName.contains(find, Qt::CaseInsensitive) || e.path.contains(find, Qt::CaseInsensitive))
            matches.append(i);
    }
    return matches;
}

namespace {
enum class Surface { Base, Rail, Field, Selected };
struct Paint {
    bool light, color;
    QString part(const QString &text, int width, Tone tone = Tone::Normal,
                 Surface surface = Surface::Base, bool elide = true) const {
        if (width <= 0) return {};
        const auto visible = cells::fit(text, width, elide);
        if (!color) return visible;
        static const char *darkInk[] = {"221;225;235","159;168;190","182;177;255","249;249;255",
                                        "131;203;255","114;220;183","255;201;128","255;149;153","154;222;217"};
        static const char *lightInk[] = {"39;45;63","81;91;115","79;64;191","23;29;51",
                                         "17;86;162","5;110;85","144;73;3","178;41;53","13;94;102"};
        static const char *darkPaper[] = {"22;24;32","29;32;43","36;40;54","54;54;83"};
        static const char *lightPaper[] = {"250;251;255","240;243;250","231;235;246","218;218;250"};
        const auto ink = (light ? lightInk : darkInk)[int(tone)];
        const auto paper = (light ? lightPaper : darkPaper)[int(surface)];
        return QStringLiteral("\x1b[%1;38;2;%2;48;2;%3m")
            .arg(tone == Tone::Title || tone == Tone::User ? "1" : "0",
                 QString::fromLatin1(ink), QString::fromLatin1(paper)) + visible;
    }
    QString pair(const QString &left, Tone a, const QString &right, Tone b,
                 int w, Surface surface = Surface::Base) const {
        const int n = qMin(qMax(0,w-4), cells::width(right));
        return part(left,w-n,a,surface) + part(right,n,b,surface);
    }
};

int windowStart(int selected, int total, int space) {
    return qBound(0, selected - space / 2, qMax(0,total - space));
}
QString number(qint64 n) {
    if (n < 10000) return QString::number(n);
    return QString::number(n/1000., 'f', 1) + "k";
}

struct EditorLines {
    QStringList rows;
    QVector<int> offsets;
    int x = 0, y = 0;
    EditorLines(const QString &text, int position, int columns, int limit) {
        const QStringList all = cells::wrap(text,columns);
        int offset = 0, line = 0;
        for (; line+1 < all.size(); ++line) {
            int end = offset + all.at(line).size();
            if (end < text.size() && text.at(end) == '\n') ++end;
            if (end > position) break;
            offset = end;
        }
        const int first = windowStart(line,all.size(),limit);
        rows = all.mid(first,limit);
        int start = offset;
        for (int i=line-1; i>=first; --i) {
            if (start > 0 && text.at(start-1) == '\n') --start;
            start -= all.at(i).size();
        }
        for (const auto &row : rows) {
            offsets.append(start);
            start += row.size();
            if (start < text.size() && text.at(start) == '\n') ++start;
        }
        y = line-first;
        x = cells::width(text.mid(offset,qMax(0,position-offset)));
    }
};

QVector<Line> welcome(const View &s, int columns, int height) {
    QVector<Line> rows;
    const auto entry = s.selected();
    const bool setup = s.entries.isEmpty();
    const auto add = [&](const QString &text, Tone tone) {
        for (const auto &line : cells::wrap(text, columns)) rows.append({line,tone});
    };
    if (height >= 12) add("  >_  编程工作台", Tone::Accent);
    add(setup ? "  打开一个项目，开始工作" : "  今天想完成什么？", Tone::Title);
    if (!setup && height >= 9) add("  " + entry.path, Tone::Muted);
    if (height >= 8) rows.append(Line{});
    if (setup) {
        add("  /project <目录>   添加本地项目", Tone::User);
#ifdef Q_OS_WIN
        add("  例如  /project D:\\projects\\demo", Tone::Muted);
#else
        add("  例如  /project ~/projects/demo", Tone::Muted);
#endif
    } else {
        add(entry.project() ? "  输入任务即可新建对话" : "  输入问题或描述要完成的任务", Tone::Normal);
        add("  Ctrl+K   查找项目和对话", Tone::Muted);
    }
    add("  Ctrl+P   选择模型", Tone::Muted);
    add("  /        浏览命令", Tone::Muted);
    return rows;
}
}

Frame render(View &s, int columns, int rows) {
    Frame out;
    const Paint paint{s.light,s.color};
    // Leave the last column unused: writing the bottom-right cell can scroll a console.
    const int w = qMax(1,columns-1), h = qMax(1,rows);
    out.columns = w;
    if (w < 29 || h < 9) {
        for (int i=0; i<h; ++i)
            out.rows << paint.part(i == 0 ? " 终端过小，请放大窗口" : i == 1 ? " 最小 30 × 9" : "", w, Tone::Warning);
        return out;
    }
    const bool showRail = w >= 95 && (s.sidebar || s.nav);
    const bool navOnly = s.nav && !showRail;
    const int rail = showRail ? qBound(25,w/4,34) : 0;
    const int body = w - (showRail ? rail+1 : 0);
    const int bodyX = w-body;
    out.rail = navOnly ? w : rail;
    const int inner = body - 4;
    const auto entry = s.selected();
    const bool reviewing = s.reviewing();
    const bool approval = reviewing && !s.question();
    const bool info = s.page == Page::Report;
    const bool models = s.page == Page::Models;
    const bool chat = !models && !info;
    const bool editing = !s.nav && chat && !approval;
    const QString brand = "  >_  Workbench";
    const auto status = reviewing ? (s.question() ? "等待回答" : "等待确认")
                      : s.active ? "运行中" : "就绪";
    const auto stateTone = reviewing ? Tone::Warning : s.active ? Tone::Accent : Tone::Success;
    const auto heading = entry.project() ? entry.title : entry.projectName + "  /  " + entry.title;
    const auto title = navOnly ? QString("项目与对话") : models ? QString("选择模型")
                     : info ? s.reportTitle : s.current < 0 ? QString("新对话") : heading;
    const auto statusText = s.active && body >= 52
        ? QString("  %1  ·  调用 %2 次  ").arg(status).arg(s.calls) : QString("  %1  ").arg(status);
    const auto railColor = s.nav ? Tone::Title : Tone::Accent;
    const auto leftPart = [&](const QString &label, Tone tone=Tone::Muted, Surface bg=Surface::Rail) {
        return showRail ? paint.part(label,rail,tone,bg) + paint.part("│",1,Tone::Muted) : QString();
    };
    const bool back = navOnly || !chat || s.nav;
    const QString menu = back ? " [返回] " : !showRail ? " [项目] " : "";
    out.rows << leftPart(brand,railColor)
        + paint.pair(menu.isEmpty() ? "  "+title : menu+title,Tone::Title,statusText,stateTone,body);
    if (!menu.isEmpty())
        out.hits.append({back ? Action::Back : Action::Navigation,bodyX,0,cells::width(menu)});
    const int count = s.entries.size();
    const auto nav = s.navigation();
    const int index = s.nav ? s.navIndex : s.current;
    const auto navTitle = s.nav ? (s.filter.isEmpty() ? "  输入关键词搜索…" : "  / "+s.filter)
                                : QString("  项目与对话  %1").arg(count);
    const QString border(body,QChar(0x2500));
    out.rows << leftPart(navTitle, s.nav ? Tone::User : Tone::Muted, s.nav ? Surface::Selected : Surface::Rail)
        + paint.part(navOnly ? navTitle : border,body,navOnly ? Tone::User : Tone::Muted);
    const int available = h-2;
    if (showRail || navOnly) {
        out.navSpace = available-1;
        out.navStart = s.navTop < 0 ? windowStart(index,nav.size(),out.navSpace)
                                     : qMin(s.navTop,qMax(0,int(nav.size())-out.navSpace));
        if (showRail && !s.nav) out.hits.append({Action::Navigation,0,1,rail});
    }
    const auto navRow = [&](int row, int size) {
        const int pos = out.navStart+row;
        if (pos >= nav.size()) return paint.part(row == 0 ? (s.filter.isEmpty() ? "  尚无项目" : "  无匹配结果") : "",
                                                size,Tone::Muted,Surface::Rail);
        const auto &e = s.entries.at(nav.at(pos));
        out.hits.append({Action::Entry,0,row+2,size,nav.at(pos),e.key()});
        const bool selected = pos == index;
        const auto bg = selected ? Surface::Selected : Surface::Rail;
        const auto tone = selected ? Tone::Title : e.project() ? Tone::Accent : Tone::Normal;
        const QString prefix = selected ? (s.nav ? " > " : " | ") : "   ";
        const QString mark = e.activity == 2 ? " ! " : e.activity == 1 ? " * " : "";
        const auto text = prefix + (e.project() ? "+ " : "  ") + e.title;
        return paint.pair(text, tone, mark, e.activity == 2 ? Tone::Warning : Tone::Success, size,bg);
    };
    if (navOnly) {
        for (int i=0;i<available-1;++i) out.rows << navRow(i,w);
        out.rows << paint.part("  ↑↓ 选择  Enter 打开  Esc 返回",w,Tone::Accent,Surface::Field);
        out.hits.append({Action::Back,w-12,h-1,12});
        return out;
    }

    const EditorLines editor(s.input,s.cursor,inner-2,qBound(1,h/6,5));
    const bool composer = chat && !approval;
    const int inputRows = composer ? int(editor.rows.size()) : 0;
    const QString controls = s.nav ? "↑↓ 选择   Enter 打开   Ctrl+N 新对话   Esc 返回"
        : models ? "↑↓ 选择   Enter 使用   Esc 返回"
        : info ? "↑↓ 滚动   PgUp/PgDn 翻页   Esc 返回"
        : reviewing ? approvalKeys(s.pending)
        : !s.suggestions().isEmpty() ? "↑↓ 选择   Tab 补全   Enter 确认   Esc 收起"
        : s.active ? "Enter 补充   Ctrl+C 停止   Tab 导航   Ctrl+R 过程"
        : body < 58 ? "Enter 发送  Tab 导航  / 命令"
        : "Enter 发送   Tab 导航   Ctrl+N 新对话   / 命令   F1 帮助";
    const auto footerKeys = reviewing && !s.nav && chat ? cells::wrap(controls,inner).mid(0, qMax(1,available-4))
                                                       : QStringList{controls};
    const auto suggestions=s.suggestions();
    const bool showStatus = !s.status.isEmpty() && (s.error || (!s.nav && !reviewing && suggestions.isEmpty()))
                            && !info && !models;
    QStringList notices;
    if (showStatus) {
        const int limit = s.error && h >= 15 ? 3 : 1;
        notices = cells::wrap(s.status,inner);
        if (notices.size() > limit) {
            notices = notices.mid(0,limit);
            notices.last() = cells::fit(notices.last()+"…",inner,true);
        }
    }
    const int padded = composer && h>=17 ? 2 : 0;
    const int footer = inputRows + padded + 1 + int(notices.size()) + int(footerKeys.size());
    const int space = available-footer;
    QVector<QString> content;
    const auto bodyLine = [&](const QString &text, Tone tone=Tone::Normal, Surface bg=Surface::Base) {
        return paint.part("  "+text,body,tone,bg);
    };
    const int options=std::min({int(suggestions.size()),6,qMax(0,space-2)});
    const int visible=space-options;
    s.pageRows=qMax(1,visible-1);
    if (models) {
        const int slotsCount = qMax(1,visible-2);
        const int start = windowStart(s.modelIndex,s.models.size(),slotsCount);
        for (int i=start; i<s.models.size() && i<start+slotsCount; ++i) {
            const auto &m=s.models.at(i);
            out.hits.append({Action::Model,bodyX,2+int(content.size()),body,i,m.id});
            const bool chosen=i==s.modelIndex;
            const QString flag=!m.enabled ? "停用" : !m.ready() ? "待配置" : m.id==s.provider ? "当前" : m.modes;
            content << paint.pair((chosen ? "  > " : "    ")+m.label(),chosen ? Tone::Title : Tone::Normal,
                                  "  "+flag+"  ",m.ready()?Tone::Success:Tone::Muted,body,
                                  chosen?Surface::Selected:Surface::Base);
        }
        if (s.models.isEmpty()) content << bodyLine("尚无模型连接",Tone::Warning);
        if (visible>=3) {
            while (content.size()<visible-2) content << bodyLine("");
            const auto model=s.models.value(s.modelIndex);
            content << bodyLine(model.ready()? "ID  "+model.id : "请在桌面能力中心或 CLI 配置模型",Tone::Muted);
            content << bodyLine(s.error ? s.status : "选择后用于本对话的下一轮请求",s.error?Tone::Warning:Tone::Accent);
        }
    } else {
        const bool notice = !info && reviewing;
        const bool empty = !info && !notice && s.messages.isEmpty() && s.live.isEmpty() && !s.active;
        QVector<Line> lines, streamed;
        if (info) {
            for (const auto &line : s.report)
                for (const auto &chunk : cells::wrap(line.text,inner)) lines.append({chunk,line.tone});
        } else if (notice) lines=approvalLines(s.pending,inner);
        else if (empty) lines=welcome(s,inner,visible);
        else {
            auto &history = s.history;
            if (history.columns != inner || history.expanded != s.expanded || history.toggled != s.toggled
                || history.messages != s.messages) {
                history = {s.messages,chatLines(s.messages,{},inner,s.expanded,s.toggled),inner,s.expanded,s.toggled};
            }
            lines = history.lines;
            if (!s.live.isEmpty()) {
                streamed = chatLines({},s.live,inner,s.expanded);
                if (!lines.isEmpty()) streamed.prepend(Line{});
            }
        }
        const int total = int(lines.size()+streamed.size());
        const bool fromTop=info || notice || empty;
        const int limit=qMax(0,total-visible);
        out.fromTop = fromTop;
        out.scrollLimit = limit;
        if (!fromTop && s.scroll > 0 && s.lastChatLimit >= 0)
            s.scroll += limit-s.lastChatLimit; // Keep the first visible line fixed while output streams.
        s.lastChatLimit = fromTop ? -1 : limit;
        if (s.anchorGroup >= 0 && !fromTop) {
            // Keep the clicked summary on screen even when a very long tool result opens.
            for (int i=0; i<lines.size(); ++i) {
                if (lines.at(i).group != s.anchorGroup) continue;
                s.scroll = limit - (i - s.anchorRow);
                break;
            }
            s.anchorGroup = -1;
        }
        s.scroll=qBound(0,s.scroll,limit);
        const int first=fromTop ? s.scroll : limit-s.scroll;
        if (empty) for (int j=0;j<(visible-lines.size())/3;++j) content << bodyLine("");
        for (int i=first; i<total && content.size()<visible; ++i) {
            const auto &line=i<lines.size() ? lines.at(i) : streamed.at(i-lines.size());
            const int y=2+int(content.size());
            out.sources.insert(y,{bodyX+2+cells::width(line.text.left(line.decoration)),
                                  line.text.mid(line.decoration),line.continued});
            if (line.group >= 0) out.hits.append({Action::Steps,bodyX,y,body,line.group,entry.key()});
            if (empty) {
                if (line.text.startsWith("  Ctrl+P")) out.hits.append({Action::Models,bodyX,y,body});
                if (line.text.startsWith("  Ctrl+K")) out.hits.append({Action::Navigation,bodyX,y,body});
                if (line.text.startsWith("  / ")) out.hits.append({Action::Commands,bodyX,y,body});
            }
            content << bodyLine(line.text,line.tone,line.tone==Tone::Code ? Surface::Field : Surface::Base);
        }
        if (limit>0) {
            const auto latest = (!fromTop && s.scroll && body>=48) ? " [回到底部] " : "";
            const auto position=QString("  %1–%2 / %3  %4").arg(first+1).arg(first+visible).arg(total).arg(latest);
            if (!fromTop && s.scroll) out.hits.append({Action::Latest,w-cells::width(position),1,cells::width(position)});
            out.rows[1] = leftPart(navTitle,s.nav ? Tone::User : Tone::Muted,s.nav ? Surface::Selected : Surface::Rail)
                +paint.pair(border.left(body-cells::width(position)),Tone::Muted,position,Tone::Muted,body);
        }
    }
    while (content.size()<visible) content << bodyLine("");
    if (options) {
        const int start=windowStart(s.commandIndex,suggestions.size(),options);
        for (int i=start; i<start+options; ++i) {
            const auto &command=suggestions.at(i);
            out.hits.append({Action::Completion,bodyX,2+int(content.size()),body,i,command.name});
            const bool selected=i==s.commandIndex;
            content << bodyLine((selected ? "> " : "  ")+command.name.leftJustified(16,' ')+command.hint,
                                selected?Tone::Title:Tone::Normal,selected?Surface::Selected:Surface::Rail);
        }
    }
    for (const auto &notice : notices)
        content << bodyLine(notice,s.error ? Tone::Error : s.active ? Tone::User : Tone::Muted);
    if (composer) {
        if (padded) content << bodyLine("",Tone::Muted,Surface::Field);
        if (editing) {
            out.cursorX=(showRail?rail+1:0)+4+editor.x;
            out.cursorY=2+content.size()+editor.y;
        }
        for (int i=0; i<inputRows; ++i) {
            out.hits.append({Action::Editor,bodyX,2+int(content.size()),body,editor.offsets.at(i),editor.rows.at(i)});
            const int start = editor.offsets.at(i);
            out.sources.insert(2+int(content.size()),{bodyX+4,editor.rows.at(i),
                start>0 && s.input.at(start-1)!='\n'});
            const QString hint = s.question() ? "输入你的回答…" : s.active ? "补充或纠正当前任务…"
                : s.entries.isEmpty() ? "输入 /project 添加项目…" : "描述任务，或输入 / 查看命令…";
            content << paint.part(i==0?"  > ":"    ",4,Tone::Accent,Surface::Field)
                     + paint.part(s.input.isEmpty()?hint:editor.rows.at(i),body-4,
                                  s.input.isEmpty()?Tone::Muted:Tone::Title,Surface::Field);
        }
        if (padded) content << bodyLine("",Tone::Muted,Surface::Field);
    }
    const auto id = s.active && !s.runningProvider.isEmpty() ? s.runningProvider : s.provider;
    QString label=id.isEmpty() ? "选择模型  Ctrl+P" : "模型不可用  Ctrl+P";
    for (const auto &m : s.models) if (m.id==id && m.ready()) { label=m.label(); break; }
    const QString access=s.approval==3 ? "会话免审批" : s.approval==2 ? "会话自动批准"
                         : s.approval==1 ? "本轮自动批准" : "按风险审批";
    const QString usage=QString(s.usageComplete ? "" : "已知 ")+"入 "+number(s.tokensIn)+"  出 "+number(s.tokensOut);
    const QString stats=body>=48 ? usage+"   "+access : access;
    const int labelWidth = qMax(4,body-cells::width(stats)-4);
    if (!reviewing && !info) {
        out.hits.append({models ? Action::Back : Action::Models,bodyX,2+int(content.size()),labelWidth});
        label = "▾ " + label;
    }
    content << paint.pair("  "+label,Tone::Accent,"  "+stats+"  ",s.approval ? Tone::Warning : Tone::Muted,body);
    for (const auto &key : footerKeys)
        content << bodyLine(key,reviewing && chat ? Tone::Warning : Tone::Muted, Surface::Rail);
    const auto shortcut = [&](const QString &key,Action action) {
        const auto at=controls.indexOf(key);
        if (at<0) return;
        const int x=bodyX+2+cells::width(controls.left(at));
        if (x<w) out.hits.append({action,x,h-1,qMin(w-x,cells::width(key))});
    };
    shortcut("Tab 导航",Action::Navigation);
    shortcut("Ctrl+N 新对话",Action::NewChat);
    shortcut("F1 帮助",Action::Help);
    shortcut("/ 命令",Action::Commands);
    shortcut("Esc 返回",Action::Back);
    shortcut("Esc 收起",Action::Back);
    shortcut("Ctrl+R 过程",Action::Steps);
    if (showRail) {
        out.hits.append({s.nav ? Action::Back : Action::Navigation,0,h-1,13});
        if (!s.nav) out.hits.append({Action::NewChat,13,h-1,rail-13});
    }
    for (int i=0; i<available; ++i) {
        const auto left=showRail ? (i==available-1
            ? leftPart(s.nav?"  Esc 返回":"  Ctrl+K 搜索  + 新对话",Tone::Accent)
            : navRow(i,rail)+paint.part("│",1,Tone::Muted)) : QString();
        out.rows << left+content.value(i);
    }
    return out;
}

Hit Frame::hitAt(int x, int y) const {
    for (const auto &hit : hits)
        if (hit.y == y && x >= hit.x && x < hit.x + hit.width) return hit;
    return {};
}

Selection Frame::selectionAt(int x, int y) const {
    const int left = x < rail || !rail ? 0 : rail+1;
    return {x,y,x,y,left,x<rail ? rail-1 : columns-1};
}

void Frame::showHint(const QString &text, bool light, bool color) {
    if (!rows.isEmpty()) rows.last() = Paint{light,color}.part("  "+text,columns,Tone::Title,Surface::Selected);
}

QString Frame::changes(const Frame &previous) const {
    const bool reset = previous.rows.size()!=rows.size() || columns!=previous.columns;
    QString output;
    if (reset) output="\x1b[0m\x1b[2J";
    for (int y=0; y<rows.size(); ++y) {
        if (!reset && previous.rows.at(y)==rows.at(y)) continue;
        output += QString("\x1b[%1;1H").arg(y+1) + rows.at(y) + "\x1b[K\x1b[0m";
    }
    if (output.isEmpty() && cursorX==previous.cursorX && cursorY==previous.cursorY) return {};
    output.prepend("\x1b[?25l");
    if (cursorX>=0) output += QString("\x1b[%1;%2H\x1b[?25h").arg(cursorY+1).arg(cursorX+1);
    return output;
}
} // namespace tui
