#include "mouse.hpp"
#include <QList>

namespace tui {
std::optional<MouseEvent> sgrMouse(const QByteArray &report) {
    if (!report.startsWith("[<") || (!report.endsWith('m') && !report.endsWith('M'))) return {};
    const auto fields = report.mid(2,report.size()-3).split(';');
    if (fields.size() != 3) return {};
    int values[3]{};
    for (int i=0; i<3; ++i) {
        if (fields[i].isEmpty() || fields[i].size() > 6) return {};
        for (auto digit : fields[i]) {
            if (digit < '0' || digit > '9') return {};
            values[i] = values[i]*10 + digit-'0';
        }
    }
    if (!values[1] || !values[2]) return {};
    const int button = values[0] & ~(4 | 8 | 16); // Shift, Alt, Ctrl
    const int x = values[1]-1, y = values[2]-1;
    if (report.endsWith('m')) {
        if (button == 0) return MouseEvent{Pointer::Release,x,y};
        return {};
    }
    switch (button) {
    case 0:  return MouseEvent{Pointer::Press,x,y};
    case 2:  return MouseEvent{Pointer::Copy,x,y};
    case 32: return MouseEvent{Pointer::Move,x,y};
    case 64: return MouseEvent{Pointer::Wheel,x,y,-1};
    case 65: return MouseEvent{Pointer::Wheel,x,y,1};
    default: return {};
    }
}
} // namespace tui
