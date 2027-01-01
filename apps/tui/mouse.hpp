#pragma once

#include <QByteArray>
#include <optional>

namespace tui {

enum class Pointer { Press, Move, Release, Wheel, Copy };
struct MouseEvent {
    Pointer type;
    int x, y;        // Zero-based screen cells.
    int steps = 0;   // Wheel notches, positive towards the end of the document.
};

// An SGR mouse report without its leading ESC, for example "[<0;5;3M".
std::optional<MouseEvent> sgrMouse(const QByteArray &report);

} // namespace tui
