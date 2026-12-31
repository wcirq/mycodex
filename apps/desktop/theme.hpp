#pragma once

#include <QObject>
#include <QPalette>

enum class ThemeMode { System, Dark, Light };

class ThemeManager final : public QObject {
    Q_OBJECT
public:
    static ThemeManager &instance();
    ThemeMode mode() const { return mode_; }
    bool dark() const { return dark_; }
    void setMode(ThemeMode mode);
signals:
    void themeChanged(bool dark);
private:
    ThemeManager();
    void apply();
    bool systemIsDark() const;
    ThemeMode mode_ = ThemeMode::System;
    bool dark_ = false;
    QPalette systemPalette_;
};
