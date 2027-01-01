#include "fullscreen.hpp"

#include "cells.hpp"
#include <cstring>
#include <QSocketNotifier>
#include <QTextStream>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <QProcess>
#include <QStandardPaths>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace tui {
Fullscreen::~Fullscreen() {
    if (screenEntered_) write("\x1b[0m\x1b[?1002l\x1b[?1006l\x1b[?2004l\x1b[?25h\x1b[?1049l");
#ifdef Q_OS_WIN
    if (inputHandle_) SetConsoleMode(static_cast<HANDLE>(inputHandle_), originalInputMode_);
    if (outputHandle_) SetConsoleMode(static_cast<HANDLE>(outputHandle_), originalOutputMode_);
#else
    if (originalTermios_) {
        tcsetattr(STDIN_FILENO, TCSANOW, originalTermios_);
        delete originalTermios_;
    }
    if (originalFlags_ >= 0) fcntl(STDIN_FILENO, F_SETFL, originalFlags_);
#endif
}

int Fullscreen::run() {
#ifdef Q_OS_WIN
    inputHandle_ = GetStdHandle(STD_INPUT_HANDLE);
    outputHandle_ = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(static_cast<HANDLE>(inputHandle_), &originalInputMode_)
        || !GetConsoleMode(static_cast<HANDLE>(outputHandle_), &originalOutputMode_)) {
        QTextStream(stderr) << "全屏 TUI 需要真实终端。请打开 Open-TUI.cmd。\n";
        inputHandle_ = outputHandle_ = nullptr;
        return 1;
    }
    const DWORD raw = (originalInputMode_ & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT
                                             | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_QUICK_EDIT_MODE))
                       | ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT;
    if (!SetConsoleMode(static_cast<HANDLE>(inputHandle_), raw)
        || !SetConsoleMode(static_cast<HANDLE>(outputHandle_), originalOutputMode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        QTextStream(stderr) << "终端不支持 ANSI 显示，请在 Windows Terminal 中运行。\n";
        return 1;
    }
    connect(&poll_, &QTimer::timeout, this, [this]() {
        DWORD count = 0;
        if (!GetNumberOfConsoleInputEvents(static_cast<HANDLE>(inputHandle_), &count)) return;
        while (count-- > 0) {
            INPUT_RECORD record{}; DWORD read = 0;
            if (!ReadConsoleInputW(static_cast<HANDLE>(inputHandle_), &record, 1, &read) || !read) break;
            if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) { dirty_ = true; continue; }
            if (record.EventType == MOUSE_EVENT) {
                const auto &m = record.Event.MouseEvent;
                CONSOLE_SCREEN_BUFFER_INFO info{};
                if (!GetConsoleScreenBufferInfo(static_cast<HANDLE>(outputHandle_), &info)) continue;
                const int x = m.dwMousePosition.X-info.srWindow.Left;
                const int y = m.dwMousePosition.Y-info.srWindow.Top;
                const bool left = m.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED;
                if (m.dwEventFlags == MOUSE_WHEELED) {
                    wheelDelta_ += static_cast<SHORT>(HIWORD(m.dwButtonState));
                    if (const int turns = wheelDelta_ / WHEEL_DELTA) mouse({Pointer::Wheel,x,y,-turns});
                    wheelDelta_ %= WHEEL_DELTA;
                } else if (m.dwEventFlags == MOUSE_MOVED) {
                    if (left) mouse({Pointer::Move,x,y});
                } else if (!m.dwEventFlags || m.dwEventFlags == DOUBLE_CLICK) {
                    if (left) mouse({Pointer::Press,x,y});
                    else if (m.dwButtonState & RIGHTMOST_BUTTON_PRESSED) mouse({Pointer::Copy,x,y});
                    else if (!m.dwButtonState) mouse({Pointer::Release,x,y});
                }
                continue;
            }
            if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) continue;
            const auto &e = record.Event.KeyEvent;
            const auto vk = e.wVirtualKeyCode;
            const bool ctrl = (e.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED))
                           && !(e.dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED));
            int code = 0;
            switch (vk) {
            case VK_UP: code = Up; break;
            case VK_DOWN: code = Down; break;
            case VK_LEFT: code = Left; break;
            case VK_RIGHT: code = Right; break;
            case VK_HOME: code = Home; break;
            case VK_END: code = End; break;
            case VK_DELETE: code = Delete; break;
            case VK_PRIOR: code = PageUp; break;
            case VK_NEXT: code = PageDown; break;
            case VK_F1: code = Help; break;
            case VK_RETURN: code = (e.dwControlKeyState & SHIFT_PRESSED) ? 10 : 13; break;
            case VK_BACK: code = 8; break;
            case VK_TAB: code = 9; break;
            case VK_ESCAPE: code = 27; break;
            default:
                if (ctrl && vk >= 'A' && vk <= 'Z') code = vk - 'A' + 1;
                else if (!e.uChar.UnicodeChar) continue;
                else if (e.uChar.UnicodeChar < 32) code = e.uChar.UnicodeChar;
            }
            for (int n = 0; n < e.wRepeatCount; ++n)
                key(code, code ? QString() : QString(QChar(e.uChar.UnicodeChar)));
        }
    });
#else
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        QTextStream(stderr) << "全屏 TUI 需要真实终端。\n";
        return 1;
    }
    originalTermios_ = new termios;
    tcgetattr(STDIN_FILENO, originalTermios_);
    termios raw = *originalTermios_;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_iflag &= ~(ICRNL | IXON);
    raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    originalFlags_ = fcntl(STDIN_FILENO, F_GETFL);
    fcntl(STDIN_FILENO, F_SETFL, originalFlags_ | O_NONBLOCK);
    escapeTimer_.setSingleShot(true);
    connect(&escapeTimer_, &QTimer::timeout, this, [this]() {
        if (escape_ == "\x1b") key(27);
        escape_.clear();
    });
    auto *notifier = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
    connect(notifier, &QSocketNotifier::activated, this, [this]() {
        char bytes[128]; ssize_t size = 0;
        while ((size = ::read(STDIN_FILENO, bytes, sizeof(bytes))) > 0)
            for (ssize_t i = 0; i < size; ++i) consumeByte(bytes[i]);
    });
#endif
    write("\x1b[?1049h\x1b[?25l\x1b[?1002h\x1b[?1006h");
#ifndef Q_OS_WIN
    write("\x1b[?2004h");
#endif
    screenEntered_ = true;
    refreshNavigation();
    connect(&poll_, &QTimer::timeout, this, [this]() {
        if (dirty_ || previous_.columns != terminalWidth() - 1 || previous_.rows.size() != terminalHeight()) draw();
    });
    poll_.start(33);
    connect(&activeRefresh_, &QTimer::timeout, this, [this]() {
        if (s_.active && !sessionId_.isEmpty()) refreshActive();
    });
    activeRefresh_.start(1800);
    draw();
    loop_.exec();
    return 0;
}

void Fullscreen::write(const QString &value) {
#ifdef Q_OS_WIN
    if (outputHandle_) {
        for (qsizetype offset = 0; offset < value.size();) {
            DWORD n = 0;
            if (!WriteConsoleW(static_cast<HANDLE>(outputHandle_),
                    reinterpret_cast<const wchar_t *>(value.utf16()) + offset, DWORD(value.size()-offset), &n, nullptr)
                || !n) break;
            offset += n;
        }
        return;
    }
#endif
    const QByteArray bytes = value.toUtf8();
    fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    fflush(stdout);
}

int Fullscreen::terminalWidth() const {
#ifdef Q_OS_WIN
    CONSOLE_SCREEN_BUFFER_INFO info{};
    return outputHandle_ && GetConsoleScreenBufferInfo(static_cast<HANDLE>(outputHandle_), &info)
        ? info.srWindow.Right - info.srWindow.Left + 1 : 100;
#else
    winsize size{};
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col ? size.ws_col : 100;
#endif
}
int Fullscreen::terminalHeight() const {
#ifdef Q_OS_WIN
    CONSOLE_SCREEN_BUFFER_INFO info{};
    return outputHandle_ && GetConsoleScreenBufferInfo(static_cast<HANDLE>(outputHandle_), &info)
        ? info.srWindow.Bottom - info.srWindow.Top + 1 : 30;
#else
    winsize size{};
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row ? size.ws_row : 30;
#endif
}

#ifndef Q_OS_WIN
void Fullscreen::consumeByte(char byte) {
    const auto code = static_cast<unsigned char>(byte);
    if (pasting_) {
        paste_ += byte;
        if (paste_.endsWith("\x1b[201~")) {
            paste_.chop(6);
            if (s_.page == Page::Chat && (!s_.reviewing() || s_.question()))
                insertText(cells::clean(QString::fromUtf8(paste_)));
            paste_.clear();
            pasting_ = false;
        }
        return;
    }
    if (!escape_.isEmpty() || code == 27) {
        escape_ += byte;
        escapeTimer_.start(60);
        if (escape_.size() == 1 || escape_ == "\x1b[" || escape_ == "\x1bO") return;
        if (escape_.size() < 32 && code >= 0x20 && code < 0x40) return;
        static const QHash<QByteArray, int> sequences{
            {"[A",Up},{"[B",Down},{"[C",Right},{"[D",Left},{"OA",Up},{"OB",Down},{"OC",Right},{"OD",Left},
            {"[H",Home},{"[F",End},{"OH",Home},{"OF",End},{"[1~",Home},{"[4~",End},
            {"[3~",Delete},{"[5~",PageUp},{"[6~",PageDown},{"OP",Help},{"[11~",Help}
        };
        const auto seq = escape_.mid(1);
        escape_.clear();
        escapeTimer_.stop();
        if (seq == "[200~") pasting_ = true;
        else if (const auto report = sgrMouse(seq)) mouse(*report);
        else if (sequences.contains(seq)) key(sequences.value(seq));
        else if (seq.size() == 1) { key(27); consumeByte(byte); }
        return;
    }
    if (code < 32 || code == 127) { key(code == 127 ? 8 : code); return; }
    utf8_ += byte;
    const auto lead = static_cast<unsigned char>(utf8_.front());
    if (utf8_.size() < (lead < 128 ? 1 : lead < 224 ? 2 : lead < 240 ? 3 : 4)) return;
    key(0, QString::fromUtf8(utf8_));
    utf8_.clear();
}
#endif

QString Fullscreen::writeClipboard(const QString &text) {
#ifdef Q_OS_WIN
    // Give the clipboard a real owner even under ConPTY (which has no visible HWND).
    const auto value = QString(text).replace('\n',"\r\n");
    const auto bytes = size_t(value.size()+1)*sizeof(wchar_t);
    auto block = GlobalAlloc(GMEM_MOVEABLE,bytes);
    if (!block) return "无法分配剪贴板内存";
    if (void *p = GlobalLock(block)) {
        std::memcpy(p,value.utf16(),bytes);
        GlobalUnlock(block);
        const HWND owner = CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
        if (owner) {
            if (OpenClipboard(owner)) {
                if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,block)) block = nullptr;
                CloseClipboard();
            }
            DestroyWindow(owner);
        }
    }
    if (!block) return "已复制到剪贴板";
    GlobalFree(block);
    return "剪贴板不可用，请稍后再试";
#else
    const auto bytes = text.toUtf8();
    const auto send = [&](const QString &app,const QStringList &args) {
        const auto program = QStandardPaths::findExecutable(app);
        if (program.isEmpty()) return false;
        QProcess helper;
        helper.start(program,args);
        if (!helper.waitForStarted(1000) || helper.write(bytes) != bytes.size()) return false;
        helper.closeWriteChannel();
        return helper.waitForFinished(1500) && helper.exitStatus() == QProcess::NormalExit && !helper.exitCode();
    };
    if ((!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") && send("wl-copy",{}))
        || (!qEnvironmentVariableIsEmpty("DISPLAY")
            && (send("xclip",{"-selection","clipboard","-in"}) || send("xsel",{"--clipboard","--input"}))))
        return "已复制到剪贴板";
    // A terminal may accept OSC 52 when no desktop clipboard is available.
    if (bytes.size() > 74000) return "选区过长，请缩小选区或安装 wl-copy / xclip";
    write(QStringLiteral("\x1b]52;c;")+QString::fromLatin1(bytes.toBase64())+QChar(7));
    return "已向终端请求复制，需要终端支持 OSC 52";
#endif
}

void Fullscreen::draw() {
    const int width = terminalWidth(), height = terminalHeight();
    if (previous_.columns != width-1 || previous_.rows.size() != height) clearSelection();
    const bool frozen = downX_ >= 0 || selection_.active();
    auto frame = frozen ? mouseFrame_ : render(s_,width,height);
    if (selection_.active()) {
        highlightSelection(frame.rows,selection_,s_.light,s_.color);
        frame.cursorX = frame.cursorY = -1;
        frame.showHint("[复制]  Ctrl+C 或右键复制   Esc 取消选区",s_.light,s_.color);
    } else if (copyHint_.isActive()) {
        frame.showHint(copyMessage_,s_.light,s_.color);
        frame.hits.removeIf([height](const Hit &hit) { return hit.y == height-1; });
    }
    const auto output = frame.changes(previous_);
    if (!output.isEmpty()) write(output);
    previous_ = std::move(frame);
    approvalVisible_ = !frozen && s_.reviewing() && s_.page == Page::Chat && !s_.nav
        && previous_.columns >= 29 && previous_.rows.size() >= 9;
    dirty_ = false;
}
} // namespace tui
