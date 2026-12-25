#include <mcp_ui_targets.h>

#include <Qt/PowerStripListItem.h>
#include <Qt/SocketListItem.h>
#include <mcp_server.h>
#include <mcp_ui_describe.h>

#include <QApplication>
#include <QListWidget>
#include <QStackedWidget>

#include <utility>
#include <vector>

namespace mcp_ui {
    /**
     * @brief a modal dialog blocks input to every other window, so the tools refuse to act behind
     * it just like a real user could not.
     */
    auto ensure_reachable(const QWidget *widget) -> void
    {
        auto *modal = QApplication::activeModalWidget();
        if (modal == nullptr)
        {
            return;
        }

        if (widget->window() != modal)
        {
            throw mcp_tool_error(
                "A modal dialog ('" + to_std(modal->windowTitle()) +
                "') is open and blocks the rest of the UI; use answer_dialog first.");
        }
    }

    /**
     * @return the stacked widget the widget sits in and the page of it that holds the widget,
     * {nullptr, nullptr} if it is on no page.
     */
    auto page_of(QWidget *widget) -> std::pair<QStackedWidget *, QWidget *>
    {
        for (auto *child = widget; child != nullptr; child = child->parentWidget())
        {
            if (auto *pages = qobject_cast<QStackedWidget *>(child->parentWidget()))
            {
                return {pages, child};
            }
        }

        return {nullptr, nullptr};
    }

    /**
     * @brief finds a uniquely named widget across all windows, excluding widgets hosted in list
     * rows (those are addressed with list + row).
     */
    auto find_named_widget(const std::string &name) -> QWidget *
    {
        const auto object_name = QString::fromStdString(name);

        std::vector<QWidget *> visible_matches;
        QWidget *hidden_match = nullptr;

        for (auto *window : QApplication::topLevelWidgets())
        {
            auto candidates = window->findChildren<QWidget *>(object_name);
            if (window->objectName() == object_name)
            {
                candidates.prepend(window);
            }

            for (auto *candidate : candidates)
            {
                /**
                 * findChildren() also descends into dialogs the window owns, which are top-level
                 * windows of their own: each widget is only taken for the window it is shown in,
                 * so that it is not found twice and reported as ambiguous.
                 */
                if (candidate->window() != window || hosting_list(candidate) != nullptr)
                {
                    continue;
                }

                if (candidate->isVisible())
                {
                    visible_matches.push_back(candidate);
                }
                else if (hidden_match == nullptr)
                {
                    hidden_match = candidate;
                }
            }
        }

        if (visible_matches.size() == 1)
        {
            return visible_matches.front();
        }

        if (visible_matches.size() > 1)
        {
            throw mcp_tool_error("Widget name '" + name + "' is ambiguous.");
        }

        if (hidden_match != nullptr)
        {
            /**
             * Usually the widget is on another page; naming both pages tells how to get there.
             */
            const auto [pages, page] = page_of(hidden_match);
            if (page != nullptr && page != pages->currentWidget())
            {
                throw mcp_tool_error("Widget '" + name + "' is on page '" +
                                     to_std(page->objectName()) + "', the current page is '" +
                                     current_page_name(pages) + "'.");
            }

            throw mcp_tool_error("Widget '" + name + "' exists but is not visible.");
        }

        throw mcp_tool_error("No widget named '" + name + "'; use list_widgets to see the names.");
    }

    /**
     * @brief identifies what a list row shows independently of its position: lists are rebuilt
     * (e.g. by a device list refresh) between a tool call and its deferred dispatch, so the row
     * number alone may meanwhile name another device.
     * @return "power_strip:<id>" or "socket:<index>", std::nullopt for other rows.
     */
    auto row_identity(QListWidget *list, int row) -> std::optional<std::string>
    {
        auto *row_widget = list->itemWidget(list->item(row));
        if (const auto *power_strip = qobject_cast<PowerStripListItem *>(row_widget))
        {
            return "power_strip:" + power_strip->configuration().id;
        }

        if (const auto *socket = qobject_cast<SocketListItem *>(row_widget))
        {
            return "socket:" + std::to_string(socket->socket_index());
        }

        return std::nullopt;
    }

    /**
     * @return the row that currently shows the given identity, -1 if no row does.
     */
    auto find_row(QListWidget *list, const std::string &identity) -> int
    {
        for (int row = 0; row < list->count(); ++row)
        {
            if (row_identity(list, row) == identity)
            {
                return row;
            }
        }

        return -1;
    }

    auto parse_target(const json &arguments) -> target_spec
    {
        target_spec spec{optional_string(arguments, "widget"), optional_string(arguments, "list"),
            optional_int(arguments, "row"), optional_string(arguments, "id")};

        if (spec.row.has_value() && spec.device_id.has_value())
        {
            throw mcp_tool_error("Give either 'row' or 'id', not both.");
        }

        if (spec.list_name.has_value() != (spec.row.has_value() || spec.device_id.has_value()))
        {
            throw mcp_tool_error("'list' must be given together with 'row' or 'id'.");
        }

        if (!spec.list_name.has_value() && !spec.widget_name.has_value())
        {
            throw mcp_tool_error("Either 'widget' or 'list' + 'row' must be given.");
        }

        return spec;
    }

    auto resolve_target(const target_spec &spec) -> target
    {
        const auto &widget_name = spec.widget_name;
        const auto &list_name = spec.list_name;
        const auto &device_id = spec.device_id;
        auto row = spec.row;

        if (!list_name.has_value())
        {
            return target{find_named_widget(widget_name.value())};
        }

        auto *list = qobject_cast<QListWidget *>(find_named_widget(list_name.value()));
        if (list == nullptr)
        {
            throw mcp_tool_error("Widget '" + list_name.value() + "' is not a list.");
        }

        if (device_id.has_value())
        {
            const auto found = find_row(list, "power_strip:" + device_id.value());
            if (found < 0)
            {
                throw mcp_tool_error("List '" + list_name.value() + "' shows no device with id '" +
                                     device_id.value() + "'; get_ui_state lists the device ids.");
            }

            row = found;
        }

        if (row.value() < 0 || row.value() >= list->count())
        {
            throw mcp_tool_error("Row " + std::to_string(row.value()) + " is out of range, list '" +
                                 list_name.value() + "' has " + std::to_string(list->count()) +
                                 " rows.");
        }

        target result{nullptr, list, row.value(), row_identity(list, row.value())};
        if (!widget_name.has_value())
        {
            return result;
        }

        auto *row_widget = list->itemWidget(list->item(row.value()));
        QWidget *child = row_widget != nullptr ? row_widget->findChild<QWidget *>(
                                                     QString::fromStdString(widget_name.value()))
                                               : nullptr;
        if (child == nullptr)
        {
            throw mcp_tool_error("Row " + std::to_string(row.value()) + " has no widget named '" +
                                 widget_name.value() + "'.");
        }

        if (!child->isVisible())
        {
            throw mcp_tool_error("Widget '" + widget_name.value() + "' in row " +
                                 std::to_string(row.value()) + " is not visible.");
        }

        result.widget = child;
        return result;
    }

    auto target_label(const target &resolved) -> std::string
    {
        if (resolved.is_row())
        {
            return "row " + std::to_string(resolved.row) + " of '" +
                   to_std(resolved.list->objectName()) + "'";
        }

        auto label = "'" + to_std(resolved.widget->objectName()) + "'";
        if (resolved.list != nullptr)
        {
            label += " in row " + std::to_string(resolved.row) + " of '" +
                     to_std(resolved.list->objectName()) + "'";
        }

        return label;
    }

    /**
     * @brief what an action acts on, for the log. Rows are named by what they show, as their
     * position means nothing afterwards, and a socket by its device too: its click switches mains
     * power, which the application does not log itself. Action log lines are flushed right
     * away, so that they survive a crash or a killed process.
     */
    auto log_subject(const target &resolved) -> std::string
    {
        std::string row_subject;
        if (resolved.list != nullptr)
        {
            auto *row_widget = resolved.list->itemWidget(resolved.list->item(resolved.row));
            if (const auto *power_strip = qobject_cast<PowerStripListItem *>(row_widget))
            {
                const auto &configuration = power_strip->configuration();
                row_subject = "power strip '" + configuration.name + "' (" + configuration.id + ")";
            }
            else if (const auto *socket = qobject_cast<SocketListItem *>(row_widget))
            {
                const auto &configuration = socket->power_strip_configuration();
                row_subject = "socket " + std::to_string(socket->socket_index() + 1) + " '" +
                              socket->socket_configuration().name + "' of power strip '" +
                              configuration.name + "' (" + configuration.id + ")";
            }
            else
            {
                row_subject = "row " + std::to_string(resolved.row) + " of '" +
                              to_std(resolved.list->objectName()) + "'";
            }
        }

        if (resolved.is_row())
        {
            return row_subject;
        }

        auto subject = "'" + to_std(resolved.widget->objectName()) + "'";
        if (!row_subject.empty())
        {
            subject += " in " + row_subject;
        }

        return subject;
    }
} // namespace mcp_ui
