#ifndef LINUX_THEME_CHANGE_DETECTION_H
#define LINUX_THEME_CHANGE_DETECTION_H

#pragma once

#include <QString>
#include <QtGlobal>

#include <cstdint>
#include <optional>

#ifdef Q_OS_LINUX
/**
 * @brief derives the light/dark preference from the desktop settings exposed by the XDG desktop
 * portal (org.freedesktop.portal.Settings).
 *
 * @param appearance_color_scheme "color-scheme" of the "org.freedesktop.appearance" namespace
 * (0: no preference, 1: prefer dark, 2: prefer light), if known.
 * @param gtk_theme "gtk-theme" of the "org.gnome.desktop.interface" namespace (e.g. "Yaru-dark"),
 * if known.
 *
 * @return true for dark, false for light, std::nullopt when the settings state no preference.
 */
auto linux_theme_prefers_dark(const std::optional<std::uint32_t> &appearance_color_scheme,
    const std::optional<QString> &gtk_theme) -> std::optional<bool>;

/**
 * @brief starts following the OS light/dark preference through the XDG desktop portal on the
 * session bus. Whenever the preference changes, QEvent::ThemeChange is sent to every widget, the
 * same way the macOS detection does it.
 *
 * Needed because Qt before 6.5 has no QStyleHints::colorScheme() and its GTK platform theme reads
 * the palette only once at startup, so a running application cannot tell that the OS theme changed.
 *
 * Call once, after QApplication has been created.
 */
void registerForLinuxThemeChanges();

/**
 * @brief the OS light/dark preference last reported by the XDG desktop portal.
 *
 * @return true for dark, false for light, std::nullopt when the portal is unavailable, has not
 * answered yet or the OS states no preference.
 */
auto linux_os_prefers_dark() -> std::optional<bool>;
#endif

#endif // LINUX_THEME_CHANGE_DETECTION_H
