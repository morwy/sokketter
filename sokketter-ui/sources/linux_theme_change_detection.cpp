#include "linux_theme_change_detection.h"

#ifdef Q_OS_LINUX

#    include <app_logger.h>

#    include <QApplication>
#    include <QCoreApplication>
#    include <QDBusConnection>
#    include <QDBusError>
#    include <QDBusMessage>
#    include <QDBusPendingCallWatcher>
#    include <QDBusPendingReply>
#    include <QDBusVariant>
#    include <QEvent>
#    include <QObject>
#    include <QPointer>
#    include <QVariant>
#    include <QWidget>

#    include <spdlog/spdlog.h>

namespace {

    constexpr auto PORTAL_SERVICE = "org.freedesktop.portal.Desktop";
    constexpr auto PORTAL_PATH = "/org/freedesktop/portal/desktop";
    constexpr auto PORTAL_SETTINGS_INTERFACE = "org.freedesktop.portal.Settings";

    constexpr auto APPEARANCE_NAMESPACE = "org.freedesktop.appearance";
    constexpr auto APPEARANCE_COLOR_SCHEME_KEY = "color-scheme";
    constexpr auto GNOME_INTERFACE_NAMESPACE = "org.gnome.desktop.interface";
    constexpr auto GNOME_GTK_THEME_KEY = "gtk-theme";

    constexpr std::uint32_t APPEARANCE_PREFER_DARK = 1;
    constexpr std::uint32_t APPEARANCE_PREFER_LIGHT = 2;

    std::optional<std::uint32_t> appearance_color_scheme;
    std::optional<QString> gtk_theme;
    std::optional<bool> prefers_dark;

    /**
     * @brief the portal's Read method wraps the value in one more variant than SettingChanged does
     * (older portals even return it twice wrapped), so unwrap every level.
     */
    auto unwrap_variant(QVariant value) -> QVariant
    {
        while (value.userType() == qMetaTypeId<QDBusVariant>())
        {
            value = qvariant_cast<QDBusVariant>(value).variant();
        }

        return value;
    }

    auto send_theme_change_recursive(QWidget *widget) -> void
    {
        QEvent event(QEvent::ThemeChange);
        QCoreApplication::sendEvent(widget, &event);

        const auto children =
            widget->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
        for (auto *child : children)
        {
            send_theme_change_recursive(child);
        }
    }

    /**
     * @brief re-evaluates the preference and restyles the application if it has changed.
     */
    auto update_preference() -> void
    {
        const auto new_preference = linux_theme_prefers_dark(appearance_color_scheme, gtk_theme);
        if (new_preference == prefers_dark)
        {
            return;
        }

        prefers_dark = new_preference;

        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Detected Linux theme change: {}.",
            !prefers_dark.has_value() ? "no preference" : (*prefers_dark ? "dark" : "light"));

        const auto top_level_widgets = QApplication::topLevelWidgets();
        for (auto *widget : top_level_widgets)
        {
            send_theme_change_recursive(widget);
        }
    }

    auto store_setting(const QString &setting_namespace, const QString &key, const QVariant &value)
        -> bool
    {
        if (setting_namespace == APPEARANCE_NAMESPACE && key == APPEARANCE_COLOR_SCHEME_KEY)
        {
            bool is_converted = false;
            const auto color_scheme = value.toUInt(&is_converted);
            if (!is_converted)
            {
                return false;
            }

            appearance_color_scheme = color_scheme;
            return true;
        }

        if (setting_namespace == GNOME_INTERFACE_NAMESPACE && key == GNOME_GTK_THEME_KEY)
        {
            gtk_theme = value.toString();
            return true;
        }

        return false;
    }

    auto read_setting_async(QObject *context, const QString &setting_namespace, const QString &key)
        -> void
    {
        auto message = QDBusMessage::createMethodCall(
            PORTAL_SERVICE, PORTAL_PATH, PORTAL_SETTINGS_INTERFACE, QStringLiteral("Read"));
        message << setting_namespace << key;

        auto *watcher =
            new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), context);
        QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context,
            [setting_namespace, key](QDBusPendingCallWatcher *finished_watcher) {
                const QDBusPendingReply<QVariant> reply = *finished_watcher;
                finished_watcher->deleteLater();

                if (reply.isError())
                {
                    SPDLOG_LOGGER_DEBUG(APP_LOGGER,
                        "Could not read {} {} from the desktop portal: {}",
                        setting_namespace.toStdString(), key.toStdString(),
                        reply.error().message().toStdString());
                    return;
                }

                if (store_setting(setting_namespace, key, unwrap_variant(reply.value())))
                {
                    update_preference();
                }
            });
    }

    /**
     * @brief receives the SettingChanged signal of the desktop portal.
     */
    class linux_theme_listener : public QObject
    {
        Q_OBJECT

    public:
        using QObject::QObject;

    public slots:
        void setting_changed(
            const QString &setting_namespace, const QString &key, const QDBusVariant &value)
        {
            if (store_setting(setting_namespace, key, unwrap_variant(value.variant())))
            {
                update_preference();
            }
        }
    };

} // namespace

auto linux_theme_prefers_dark(const std::optional<std::uint32_t> &appearance_color_scheme,
    const std::optional<QString> &gtk_theme) -> std::optional<bool>
{
    if (appearance_color_scheme == APPEARANCE_PREFER_DARK)
    {
        return true;
    }

    if (appearance_color_scheme == APPEARANCE_PREFER_LIGHT)
    {
        return false;
    }

    /**
     * No explicit preference: GTK themes carry their dark variant in the name (e.g. "Yaru-dark",
     * "Adwaita-dark", or "Adwaita:dark" when set through GTK_THEME).
     */
    if (gtk_theme.has_value() && !gtk_theme->isEmpty())
    {
        const auto theme = gtk_theme->toLower();
        return theme.endsWith(QStringLiteral("-dark")) || theme.endsWith(QStringLiteral(":dark"));
    }

    return std::nullopt;
}

void registerForLinuxThemeChanges()
{
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
    {
        SPDLOG_LOGGER_DEBUG(
            APP_LOGGER, "No D-Bus session bus, the OS theme is only read at startup.");
        return;
    }

    auto *listener = new linux_theme_listener(qApp);

    const bool is_connected = bus.connect(PORTAL_SERVICE, PORTAL_PATH, PORTAL_SETTINGS_INTERFACE,
        QStringLiteral("SettingChanged"), listener,
        SLOT(setting_changed(QString, QString, QDBusVariant)));
    if (!is_connected)
    {
        SPDLOG_LOGGER_DEBUG(APP_LOGGER, "Could not subscribe to the desktop portal settings: {}",
            bus.lastError().message().toStdString());
    }

    /**
     * Read the current values asynchronously so a slow or missing portal never delays startup.
     */
    read_setting_async(listener, APPEARANCE_NAMESPACE, APPEARANCE_COLOR_SCHEME_KEY);
    read_setting_async(listener, GNOME_INTERFACE_NAMESPACE, GNOME_GTK_THEME_KEY);
}

auto linux_os_prefers_dark() -> std::optional<bool>
{
    return prefers_dark;
}

#    include "linux_theme_change_detection.moc"

#endif
