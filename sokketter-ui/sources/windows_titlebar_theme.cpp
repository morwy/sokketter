#include "windows_titlebar_theme.h"

#ifdef Q_OS_WIN

#    include <app_logger.h>

#    include <QMetaObject>

#    include <Windows.h>
#    include <dwmapi.h>
#    include <spdlog/spdlog.h>

#    pragma comment(lib, "Dwmapi.lib")

namespace
{

auto set_immersive_dark_mode(WId window_id, const bool enabled) -> void
{
    HWND window_handle = reinterpret_cast<HWND>(window_id);
    BOOL use_dark_mode = enabled ? TRUE : FALSE;

    const DWORD DWMWA_USE_IMMERSIVE_DARK_MODE = 20;
    const DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1 = 19;

    HRESULT result = DwmSetWindowAttribute(
        window_handle, DWMWA_USE_IMMERSIVE_DARK_MODE, &use_dark_mode, sizeof(use_dark_mode));
    if (FAILED(result))
    {
        SPDLOG_LOGGER_ERROR(APP_LOGGER,
            "DwmSetWindowAttribute() failed with error code {}, retrying with older version.",
            result);

        result = DwmSetWindowAttribute(window_handle, DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1,
            &use_dark_mode, sizeof(use_dark_mode));
        if (FAILED(result))
        {
            SPDLOG_LOGGER_ERROR(APP_LOGGER,
                "DwmSetWindowAttribute() with older version failed with error code {}.", result);
        }
    }

    SPDLOG_LOGGER_DEBUG(
        APP_LOGGER, "Set application title bar theme to {}.", enabled ? "dark" : "light");
}

} // namespace

void toggle_dark_titlebar(QWidget *window, const bool enabled)
{
    if (window == nullptr)
    {
        return;
    }

    if (!window->isVisible())
    {
        set_immersive_dark_mode(window->winId(), enabled);
        return;
    }

    /**
     * Qt's Windows platform plugin sets the title bar theme itself when a window receives
     * QEvent::ApplicationPaletteChange, which follows a theme switch (QApplication::setPalette()):
     * it wants a dark title bar only if Windows uses the dark app mode and the application
     * palette looks dark, and writes its choice if the window's current one differs. Setting the
     * new theme before that event is handled made Qt revert a switch to dark right away, and DWM,
     * which animates the title bar color, often kept showing light even though the theme was set
     * again afterwards. So set the theme of a shown window only once the pending events are
     * handled: Qt then compares its choice against the previous theme, leaves a switch to dark
     * alone, and DWM sees a single change.
     */
    QMetaObject::invokeMethod(
        window, [window, enabled]() { set_immersive_dark_mode(window->winId(), enabled); },
        Qt::QueuedConnection);
}

#endif
