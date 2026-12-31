#include "theme.hpp"

#include <QApplication>
#include <QGuiApplication>
#include <QSettings>
#include <QStyleHints>

namespace {
QString settingValue(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::Dark: return QStringLiteral("dark");
    case ThemeMode::Light: return QStringLiteral("light");
    case ThemeMode::System: return QStringLiteral("system");
    }
    return QStringLiteral("system");
}
QPalette themedPalette(bool dark) {
    const QColor window = dark ? QColor("#17191d") : QColor("#f7f8fa");
    const QColor base = dark ? QColor("#24262c") : QColor("#ffffff");
    const QColor alternate = dark ? QColor("#2b2e35") : QColor("#edf0f4");
    const QColor text = dark ? QColor("#f0f1f3") : QColor("#20242b");
    const QColor subdued = dark ? QColor("#b5bbc5") : QColor("#566170");
    const QColor button = dark ? QColor("#30333b") : QColor("#e9edf3");
    const QColor selection = dark ? QColor("#4168aa") : QColor("#315b9d");
    const QColor selectedText("#ffffff");
    QPalette palette;
    for (QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        const QColor foreground = group == QPalette::Disabled ? subdued : text;
        palette.setColor(group, QPalette::Window, window);
        palette.setColor(group, QPalette::WindowText, foreground);
        palette.setColor(group, QPalette::Base, base);
        palette.setColor(group, QPalette::AlternateBase, alternate);
        palette.setColor(group, QPalette::Text, foreground);
        palette.setColor(group, QPalette::Button, button);
        palette.setColor(group, QPalette::ButtonText, foreground);
        palette.setColor(group, QPalette::Highlight, selection);
        palette.setColor(group, QPalette::HighlightedText, selectedText);
        palette.setColor(group, QPalette::ToolTipBase, base);
        palette.setColor(group, QPalette::ToolTipText, text);
        palette.setColor(group, QPalette::Link, dark ? QColor("#a9c6fa") : QColor("#225ba9"));
        palette.setColor(group, QPalette::PlaceholderText, subdued);
    }
    return palette;
}
}

ThemeManager &ThemeManager::instance() {
    static ThemeManager *manager = new ThemeManager;
    return *manager;
}

ThemeManager::ThemeManager() : systemPalette_(qApp->palette()) {
    const QString saved = QSettings().value("appearance/theme", "system").toString();
    mode_ = saved == "dark" ? ThemeMode::Dark : saved == "light" ? ThemeMode::Light : ThemeMode::System;
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this](Qt::ColorScheme) { if (mode_ == ThemeMode::System) apply(); });
    apply();
}

bool ThemeManager::systemIsDark() const {
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark) return true;
    if (scheme == Qt::ColorScheme::Light) return false;
    return systemPalette_.color(QPalette::Window).lightness() < 128;
}

void ThemeManager::setMode(ThemeMode mode) {
    mode_ = mode;
    QSettings().setValue("appearance/theme", settingValue(mode));
    apply();
}

void ThemeManager::apply() {
    dark_ = mode_ == ThemeMode::Dark || (mode_ == ThemeMode::System && systemIsDark());
    qApp->setPalette(themedPalette(dark_));
    emit themeChanged(dark_);
}
