#ifndef WINDOWS_TITLEBAR_THEME_H
#define WINDOWS_TITLEBAR_THEME_H

#pragma once

#include <QWidget>
#include <QtGlobal>

#ifdef Q_OS_WIN
/**
 * @brief switches the title bar of a top-level window between the dark and the light theme.
 */
void toggle_dark_titlebar(QWidget *window, const bool enabled);
#endif

#endif // WINDOWS_TITLEBAR_THEME_H
