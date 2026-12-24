#include <mcp_ui_tools.h>

#include <ClickableLabel.h>
#include <Qt/EmptyPowerStripListItem.h>
#include <Qt/Header2Label.h>
#include <Qt/HeaderLabel.h>
#include <Qt/PowerStripListItem.h>
#include <Qt/SocketListItem.h>
#include <Qt/SubheaderLabel.h>
#include <app_logger.h>
#include <app_settings_storage.h>
#include <mcp_server.h>

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTextEdit>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {
    using nlohmann::json;

    /**
     * @brief long texts (license browsers) are cut to keep tool results readable.
     */
    constexpr int MAX_TEXT_LENGTH = 500;

    auto to_std(const QString &text) -> std::string
    {
        return text.toStdString();
    }

    auto text_content(const std::string &text) -> json
    {
        return json{{"type", "text"}, {"text", text}};
    }

    /**
     * @brief serializes structured tool output compactly: the reader is a model, for which
     * indentation only costs tokens (pretty-printing roughly doubled the size of a state dump).
     */
    auto json_content(const json &value) -> json
    {
        return json::array(
            {text_content(value.dump(-1, ' ', false, json::error_handler_t::replace))});
    }

    /**
     * @brief strips mnemonic ampersands so that "&Yes" matches "Yes".
     */
    auto plain_button_text(const QString &text) -> QString
    {
        QString result = text;
        result.remove(QRegularExpression(QStringLiteral("&(?!&)")));
        return result.trimmed();
    }

    auto optional_string(const json &arguments, const char *key) -> std::optional<std::string>
    {
        if (!arguments.contains(key) || arguments[key].is_null())
        {
            return std::nullopt;
        }

        return arguments[key].get<std::string>();
    }

    /**
     * @brief an integer argument, read strictly. The JSON library's own conversion turns 1.9 and
     * true into 1 and wraps 4294967296 to 0, so a wrong 'row' would click a different row than
     * asked for, which on the socket list switches a different socket. Whole floats such as 2.0
     * are accepted, as JSON Schema counts them as integers.
     */
    auto optional_int(const json &arguments, const char *key) -> std::optional<int>
    {
        const auto it = arguments.find(key);
        if (it == arguments.end() || it->is_null())
        {
            return std::nullopt;
        }

        const auto out_of_range = [key]() {
            return mcp_tool_error("'" + std::string(key) + "' is out of range.");
        };

        if (it->is_number_unsigned())
        {
            const auto value = it->get<std::uint64_t>();
            if (value > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            {
                throw out_of_range();
            }

            return static_cast<int>(value);
        }

        if (it->is_number_integer())
        {
            const auto value = it->get<std::int64_t>();
            if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
            {
                throw out_of_range();
            }

            return static_cast<int>(value);
        }

        if (it->is_number_float())
        {
            const auto value = it->get<double>();
            if (std::isfinite(value) && std::trunc(value) == value)
            {
                if (value < std::numeric_limits<int>::min() ||
                    value > std::numeric_limits<int>::max())
                {
                    throw out_of_range();
                }

                return static_cast<int>(value);
            }
        }

        throw mcp_tool_error("'" + std::string(key) + "' must be an integer.");
    }

    auto is_internal_widget(const QWidget *widget) -> bool
    {
        return widget->objectName().startsWith(QStringLiteral("qt_"));
    }

    /**
     * @brief the list widget a widget is hosted in as a row widget, if any.
     */
    auto hosting_list(const QWidget *widget) -> QListWidget *
    {
        for (auto *parent = widget->parentWidget(); parent != nullptr;
            parent = parent->parentWidget())
        {
            if (auto *list = qobject_cast<QListWidget *>(parent))
            {
                return list;
            }
        }

        return nullptr;
    }

    /**
     * @brief visible top-level windows, the main window first.
     */
    /**
     * @brief whether a top-level widget is a window a user works with (a dialog, a message box,
     * another window) rather than a transient one: tooltips, open menus and combo box popups are
     * top-level windows as well, but they are neither dialogs nor something to answer.
     */
    auto is_user_window(const QWidget *widget) -> bool
    {
        switch (widget->windowType())
        {
        case Qt::Window:
        case Qt::Dialog:
        case Qt::Sheet:
            return true;
        default:
            return false;
        }
    }

    auto visible_windows(QMainWindow *main_window) -> std::vector<QWidget *>
    {
        std::vector<QWidget *> windows;
        if (main_window->isVisible())
        {
            windows.push_back(main_window);
        }

        for (auto *widget : QApplication::topLevelWidgets())
        {
            if (widget != main_window && widget->isVisible() && widget->isWindow() &&
                is_user_window(widget))
            {
                windows.push_back(widget);
            }
        }

        return windows;
    }

    /**
     * @brief stands in for any non-empty password: a mask as long as the password would carry
     * its length into the agent's transcript and logs, which outlive the screen.
     */
    constexpr auto PASSWORD_MASK = "********";

    /**
     * @brief text a user would read on the widget; secrets typed into password fields are masked.
     * An empty password field stays empty, so that whether one was entered is still visible.
     */
    auto widget_text(const QWidget *widget) -> std::optional<std::string>
    {
        if (const auto *line_edit = qobject_cast<const QLineEdit *>(widget))
        {
            if (line_edit->echoMode() != QLineEdit::Normal)
            {
                return line_edit->text().isEmpty() ? std::string() : std::string(PASSWORD_MASK);
            }

            return to_std(line_edit->text());
        }

        if (const auto *label = qobject_cast<const QLabel *>(widget))
        {
            return to_std(label->text());
        }

        if (const auto *button = qobject_cast<const QAbstractButton *>(widget))
        {
            return to_std(plain_button_text(button->text()));
        }

        if (const auto *text_edit = qobject_cast<const QTextEdit *>(widget))
        {
            auto text = text_edit->toPlainText();
            if (text.size() > MAX_TEXT_LENGTH)
            {
                text = text.left(MAX_TEXT_LENGTH) + QStringLiteral("…");
            }

            return to_std(text);
        }

        if (const auto *combo_box = qobject_cast<const QComboBox *>(widget))
        {
            return to_std(combo_box->currentText());
        }

        if (const auto *spin_box = qobject_cast<const QAbstractSpinBox *>(widget))
        {
            return to_std(spin_box->text());
        }

        return std::nullopt;
    }

    /**
     * @brief widgets worth reporting to the agent: anything it can read or interact with.
     */
    auto is_interesting_widget(const QWidget *widget) -> bool
    {
        if (qobject_cast<const QListWidget *>(widget) != nullptr)
        {
            return true;
        }

        if (const auto *label = qobject_cast<const QLabel *>(widget))
        {
            /**
             * Clickable labels act as buttons, plain labels only matter when they show something.
             */
            return qobject_cast<const ClickableLabel *>(widget) != nullptr ||
                   !label->text().isEmpty();
        }

        return qobject_cast<const QAbstractButton *>(widget) != nullptr ||
               qobject_cast<const QLineEdit *>(widget) != nullptr ||
               qobject_cast<const QTextEdit *>(widget) != nullptr ||
               qobject_cast<const QComboBox *>(widget) != nullptr ||
               qobject_cast<const QAbstractSpinBox *>(widget) != nullptr;
    }

    auto geometry_of(const QWidget *widget) -> json
    {
        const QPoint position = widget->mapTo(widget->window(), QPoint(0, 0));
        return json{{"x", position.x()}, {"y", position.y()}, {"width", widget->width()},
            {"height", widget->height()}};
    }

    /**
     * @brief what widget descriptions include beyond the always-present fields.
     */
    struct describe_options
    {
        /**
         * @brief position and size within the window; only needed for layout checks, so it is
         * opt-in to keep the frequent state reads small.
         */
        bool include_geometry = false;
    };

    auto describe_row(QListWidget *list, int row, const describe_options &options) -> json;

    auto describe_widget(QWidget *widget, const describe_options &options = {}) -> json
    {
        json description{{"name", to_std(widget->objectName())},
            {"class", widget->metaObject()->className()}, {"enabled", widget->isEnabled()}};

        if (options.include_geometry)
        {
            /**
             * Position within the window (logical pixels), so layout issues can be checked.
             */
            description["geometry"] = geometry_of(widget);
        }

        if (!widget->isVisible())
        {
            description["visible"] = false;
        }

        if (qobject_cast<const ClickableLabel *>(widget) != nullptr)
        {
            description["clickable"] = true;
        }

        const auto text = widget_text(widget);
        if (text.has_value())
        {
            description["text"] = text.value();
        }

        if (const auto *button = qobject_cast<const QAbstractButton *>(widget);
            button != nullptr && button->isCheckable())
        {
            description["checked"] = button->isChecked();
        }

        if (const auto *line_edit = qobject_cast<const QLineEdit *>(widget))
        {
            description["read_only"] = line_edit->isReadOnly();
            if (line_edit->echoMode() != QLineEdit::Normal)
            {
                description["password"] = true;
            }

            if (!line_edit->placeholderText().isEmpty())
            {
                description["placeholder"] = to_std(line_edit->placeholderText());
            }
        }

        /**
         * A tooltip that only repeats the visible text (e.g. a status label mirroring its text
         * for when it is cut off) carries no information.
         */
        if (const auto tooltip = to_std(widget->toolTip());
            !tooltip.empty() && tooltip != text.value_or(""))
        {
            description["tooltip"] = tooltip;
        }

        if (auto *list = qobject_cast<QListWidget *>(widget))
        {
            auto rows = json::array();
            for (int row = 0; row < list->count(); ++row)
            {
                rows.push_back(describe_row(list, row, options));
            }

            description["rows"] = std::move(rows);
        }

        return description;
    }

    auto is_header_label(const QWidget *widget) -> bool
    {
        return qobject_cast<const HeaderLabel *>(widget) != nullptr ||
               qobject_cast<const Header2Label *>(widget) != nullptr ||
               qobject_cast<const SubheaderLabel *>(widget) != nullptr;
    }

    auto is_input_widget(const QWidget *widget) -> bool
    {
        return qobject_cast<const QLineEdit *>(widget) != nullptr ||
               qobject_cast<const QTextEdit *>(widget) != nullptr ||
               qobject_cast<const QComboBox *>(widget) != nullptr ||
               qobject_cast<const QAbstractSpinBox *>(widget) != nullptr;
    }

    /**
     * @brief summarizes a form hosted in a list row (the device configuration forms) as its
     * title, its input fields and its other controls. A field is reported as its object name
     * (for set_text), the caption label preceding it and its value; flags only appear when they
     * deviate from an editable field. Labels that only lay out the form are folded into the
     * fields, which keeps the result a fraction of a full widget description.
     */
    auto describe_form(QWidget *row_widget, const describe_options &options, json &description)
        -> void
    {
        auto fields = json::array();
        auto controls = json::array();
        auto texts = json::array();
        std::optional<std::string> caption;

        auto flush_caption = [&]() {
            if (caption.has_value())
            {
                texts.push_back(caption.value());
                caption.reset();
            }
        };

        for (auto *child : row_widget->findChildren<QWidget *>())
        {
            if (is_internal_widget(child) || !child->isVisible())
            {
                continue;
            }

            if (is_input_widget(child))
            {
                json field{{"name", to_std(child->objectName())},
                    {"value", widget_text(child).value_or("")}};
                if (caption.has_value())
                {
                    field["label"] = caption.value();
                    caption.reset();
                }

                if (!child->isEnabled())
                {
                    field["enabled"] = false;
                }

                if (const auto *line_edit = qobject_cast<const QLineEdit *>(child))
                {
                    if (line_edit->isReadOnly())
                    {
                        field["read_only"] = true;
                    }

                    if (line_edit->echoMode() != QLineEdit::Normal)
                    {
                        field["password"] = true;
                    }
                }

                if (options.include_geometry)
                {
                    field["geometry"] = geometry_of(child);
                }

                fields.push_back(std::move(field));
                continue;
            }

            if (qobject_cast<QAbstractButton *>(child) != nullptr ||
                qobject_cast<ClickableLabel *>(child) != nullptr)
            {
                flush_caption();
                controls.push_back(describe_widget(child, options));
                continue;
            }

            if (const auto *label = qobject_cast<QLabel *>(child);
                label != nullptr && !label->text().isEmpty())
            {
                if (is_header_label(child) && !description.contains("title"))
                {
                    description["title"] = to_std(label->text());
                    continue;
                }

                /**
                 * Any other label captions the next field; one that is not followed by a field
                 * is plain text of the form (e.g. a hint) and reported as such.
                 */
                flush_caption();
                caption = to_std(label->text());
            }
        }

        flush_caption();

        description["fields"] = std::move(fields);
        if (!controls.empty())
        {
            description["controls"] = std::move(controls);
        }

        if (!texts.empty())
        {
            description["texts"] = std::move(texts);
        }
    }

    auto describe_row(QListWidget *list, int row, const describe_options &options) -> json
    {
        auto *item = list->item(row);
        json description{{"row", row}};
        if (item == nullptr)
        {
            return description;
        }

        description["enabled"] = list->isEnabled() && item->flags().testFlag(Qt::ItemIsEnabled);

        auto *row_widget = list->itemWidget(item);
        if (row_widget == nullptr)
        {
            description["kind"] = "item";
            description["text"] = to_std(item->text());
            return description;
        }

        if (const auto *power_strip = qobject_cast<PowerStripListItem *>(row_widget))
        {
            const auto &configuration = power_strip->configuration();
            description["kind"] = "power_strip";
            description["id"] = configuration.id;
            description["name"] = configuration.name;
            description["description"] = configuration.description;
            description["type"] = sokketter::power_strip_type_to_string(configuration.type);
            description["authentication"] = sokketter::power_strip_authentication_type_to_string(
                configuration.authentication.type);

            const auto state = power_strip->state();
            description["connected"] = state.has_value() ? json(state.value()) : json(nullptr);
            return description;
        }

        if (auto *socket = qobject_cast<SocketListItem *>(row_widget))
        {
            const auto &configuration = socket->socket_configuration();
            description["kind"] = "socket";
            description["socket_index"] = socket->socket_index();
            description["name"] = configuration.name;
            description["description"] = configuration.description;
            description["configurable_reset_msec"] = configuration.configurable_reset_msec;
            description["enabled"] = description["enabled"].get<bool>() && socket->isEnabled();

            /**
             * @brief null until the background state read finished; a socket that is being toggled
             * is reported disabled.
             */
            const auto state = socket->state();
            description["powered_on"] = state.has_value() ? json(state.value()) : json(nullptr);

            if (const auto *reset_button = socket->reset_button())
            {
                description["reset_button"] = {
                    {"visible", reset_button->isVisible()}, {"enabled", reset_button->isEnabled()}};
            }

            return description;
        }

        if (qobject_cast<EmptyPowerStripListItem *>(row_widget) != nullptr)
        {
            description["kind"] = "placeholder";
            description["enabled"] = false;

            auto texts = json::array();
            for (const auto *label : row_widget->findChildren<QLabel *>())
            {
                if (!label->text().isEmpty())
                {
                    texts.push_back(to_std(label->text()));
                }
            }

            description["text"] = std::move(texts);
            return description;
        }

        description["kind"] = row_widget->metaObject()->className();
        describe_form(row_widget, options, description);
        return description;
    }

    auto describe_dialog(QWidget *window) -> json
    {
        json description{{"name", to_std(window->objectName())},
            {"class", window->metaObject()->className()}, {"title", to_std(window->windowTitle())},
            {"modal", window->isModal()}};

        auto buttons = json::array();
        if (auto *message_box = qobject_cast<QMessageBox *>(window))
        {
            description["text"] = to_std(message_box->text());
            if (!message_box->informativeText().isEmpty())
            {
                description["informative_text"] = to_std(message_box->informativeText());
            }

            for (auto *button : message_box->buttons())
            {
                buttons.push_back(to_std(plain_button_text(button->text())));
            }
        }
        else
        {
            for (auto *button : window->findChildren<QAbstractButton *>())
            {
                if (button->isVisible() && !button->text().isEmpty())
                {
                    buttons.push_back(to_std(plain_button_text(button->text())));
                }
            }
        }

        description["buttons"] = std::move(buttons);
        return description;
    }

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

    auto current_page_name(const QStackedWidget *pages) -> std::string
    {
        if (pages == nullptr || pages->currentWidget() == nullptr)
        {
            return {};
        }

        return to_std(pages->currentWidget()->objectName());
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
                if (hosting_list(candidate) != nullptr)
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

    /**
     * @brief what a tool call addresses: a named widget, a list row or a named widget inside a row.
     */
    struct target
    {
        QWidget *widget = nullptr;
        QListWidget *list = nullptr;
        int row = -1;

        /**
         * @brief row_identity() of the row at resolution time.
         */
        std::optional<std::string> identity;

        [[nodiscard]] auto is_row() const -> bool
        {
            return list != nullptr && widget == nullptr;
        }
    };

    /**
     * @brief the target arguments of a tool call, read and checked once. Small enough to be kept
     * by a deferred click, which resolves it again when it runs.
     */
    struct target_spec
    {
        std::optional<std::string> widget_name;
        std::optional<std::string> list_name;
        std::optional<int> row;
        std::optional<std::string> device_id;
    };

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

    /**
     * @brief delivers a left-button click (or double click) as real mouse events, the same way the
     * platform would, so that every handler (e.g. ClickableLabel's press handler or the list's
     * itemClicked) reacts exactly like for a user.
     */
    auto send_mouse_click(QWidget *receiver, const QPoint &position, bool is_double_click) -> void
    {
        const QPointF local(position);
        const QPointF global(receiver->mapToGlobal(position));

        auto send = [&](QEvent::Type type, Qt::MouseButtons buttons) {
            QMouseEvent event(type, local, global, Qt::LeftButton, buttons, Qt::NoModifier);
            QApplication::sendEvent(receiver, &event);
        };

        send(QEvent::MouseButtonPress, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, Qt::NoButton);

        if (is_double_click)
        {
            send(QEvent::MouseButtonDblClick, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::NoButton);
        }
    }

    /**
     * @brief runs an action on the next event loop iteration: a click may open a modal dialog whose
     * nested event loop would otherwise hold the tool response back until the dialog is closed.
     */
    auto defer(QWidget *context, std::function<void()> action) -> void
    {
        QTimer::singleShot(0, context, std::move(action));
    }

    /**
     * @brief the checks a click must pass, as a user's click would; run when the call arrives and
     * again right before the click, as other calls may have changed the UI in between.
     */
    auto ensure_clickable(const target &resolved) -> void
    {
        QWidget *checked_widget = resolved.widget != nullptr ? resolved.widget : resolved.list;
        ensure_reachable(checked_widget);

        if (!checked_widget->isEnabled())
        {
            throw mcp_tool_error("Widget " + target_label(resolved) + " is disabled.");
        }

        if (!resolved.is_row())
        {
            return;
        }

        auto *item = resolved.list->item(resolved.row);
        if (!item->flags().testFlag(Qt::ItemIsEnabled))
        {
            throw mcp_tool_error(target_label(resolved) + " is not clickable.");
        }

        /**
         * @brief a row widget is disabled while its action is in progress (a socket is disabled
         * until the device confirmed the toggle); a further click would queue a second toggle of
         * real mains power, so it is refused like the row reports itself in get_ui_state.
         */
        if (const auto *row_widget = resolved.list->itemWidget(item);
            row_widget != nullptr && !row_widget->isEnabled())
        {
            throw mcp_tool_error(target_label(resolved) +
                                 " is disabled, an action on it is still in progress; check "
                                 "get_ui_state until it is enabled again.");
        }
    }

    /**
     * @brief resolves the target of a click again right before it runs. A row given by number
     * is followed by what it showed when the call arrived: if the list was rebuilt meanwhile, the
     * click goes to the row now showing the same device or socket instead of whatever moved into
     * the old position.
     */
    auto resolve_again(target_spec spec, const target &original,
        const QPointer<QListWidget> &original_list) -> target
    {
        if (original.identity.has_value() && spec.row.has_value())
        {
            const auto row =
                original_list != nullptr ? find_row(original_list, original.identity.value()) : -1;
            if (row < 0)
            {
                throw mcp_tool_error(
                    "The row showing " + original.identity.value() + " is no longer listed.");
            }

            spec.row = row;
        }

        return resolve_target(spec);
    }

    auto perform_click(const target &resolved, bool is_double_click) -> void
    {
        if (resolved.is_row())
        {
            auto *item = resolved.list->item(resolved.row);
            resolved.list->scrollToItem(item);
            send_mouse_click(resolved.list->viewport(),
                resolved.list->visualItemRect(item).center(), is_double_click);
            return;
        }

        if (auto *button = qobject_cast<QAbstractButton *>(resolved.widget))
        {
            /**
             * QAbstractButton::click() emits pressed/released/clicked/toggled like a user click,
             * without depending on where exactly the (possibly stretched) button reacts to the
             * mouse.
             */
            button->click();
            return;
        }

        send_mouse_click(resolved.widget, resolved.widget->rect().center(), is_double_click);
    }

    /**
     * @brief clicks on the next event loop iteration and answers once the click ran.
     *
     * The checks run again right before the click: calls that arrive together (pipelined, or
     * from several connections) all pass the first check before any of them ran, and the first
     * one may open a dialog or switch the page. The answer is queued before the click, because
     * a click that opens a modal dialog only returns once the dialog is closed; the dialog's own
     * event loop sends the answer meanwhile.
     */
    auto click_tool(QMainWindow *main_window, const json &arguments, const mcp_completion &complete)
        -> void
    {
        auto spec = parse_target(arguments);
        const bool is_double_click = arguments.value("double_click", false);
        const auto resolved = resolve_target(spec);
        ensure_clickable(resolved);

        const QPointer<QListWidget> original_list(resolved.list);
        defer(main_window, [main_window, spec = std::move(spec), resolved, original_list,
                               is_double_click, complete]() {
            target current;
            try
            {
                current = resolve_again(spec, resolved, original_list);
                ensure_clickable(current);
            }
            catch (const mcp_tool_error &error)
            {
                SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP click was not performed: {}", error.what());
                APP_LOGGER->flush();
                complete([message = std::string(error.what())]() -> json {
                    throw mcp_tool_error("The click was not performed: " + message);
                });
                return;
            }
            catch (...)
            {
                /**
                 * Runs from a timer: nothing may escape into the event loop.
                 */
                complete([exception = std::current_exception()]() -> json {
                    std::rethrow_exception(exception);
                });
                return;
            }

            const auto label = target_label(current);
            QTimer::singleShot(0, main_window, [complete, label, is_double_click]() {
                complete([&label, is_double_click]() {
                    auto text =
                        std::string(is_double_click ? "Double-clicked " : "Clicked ") + label + ".";
                    if (auto *modal = QApplication::activeModalWidget())
                    {
                        text += " The dialog '" + to_std(modal->windowTitle()) +
                                "' is open now; answer it with answer_dialog.";
                    }
                    else
                    {
                        text += " Call wait_for_idle to observe the result.";
                    }

                    return json::array({text_content(text)});
                });
            });

            SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP {} {}.",
                is_double_click ? "double-clicked" : "clicked", log_subject(current));
            APP_LOGGER->flush();
            perform_click(current, is_double_click);
        });
    }

    auto set_text_tool(const json &arguments) -> json
    {
        if (!arguments.contains("text") || !arguments["text"].is_string())
        {
            throw mcp_tool_error("'text' must be given as a string.");
        }

        const auto resolved = resolve_target(parse_target(arguments));

        auto *line_edit = qobject_cast<QLineEdit *>(resolved.widget);
        if (line_edit == nullptr)
        {
            throw mcp_tool_error("Widget " + target_label(resolved) + " is not a text field.");
        }

        ensure_reachable(line_edit);

        if (!line_edit->isEnabled() || line_edit->isReadOnly())
        {
            throw mcp_tool_error("Text field " + target_label(resolved) + " is not editable.");
        }

        /**
         * Replace the content the way typing would (validators apply, textEdited is emitted),
         * unlike a programmatic setText().
         */
        line_edit->setFocus(Qt::OtherFocusReason);
        line_edit->selectAll();
        line_edit->insert(QString::fromStdString(arguments["text"].get<std::string>()));

        const bool is_submitted = arguments.value("submit", false);

        /**
         * @attention the text is not logged: it may be a device password.
         */
        SPDLOG_LOGGER_INFO(APP_LOGGER, "MCP replaced the text of {}{}.", log_subject(resolved),
            is_submitted ? " and pressed Enter" : "");
        APP_LOGGER->flush();

        if (is_submitted)
        {
            QPointer<QLineEdit> guard(line_edit);
            defer(line_edit, [guard]() {
                if (guard == nullptr)
                {
                    return;
                }

                QKeyEvent press(
                    QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
                QApplication::sendEvent(guard, &press);
                QKeyEvent release(
                    QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
                QApplication::sendEvent(guard, &release);
            });
        }

        return json::array({text_content("Text field " + target_label(resolved) +
                                         " now contains '" + widget_text(line_edit).value_or("") +
                                         "'" + (is_submitted ? " and Enter was pressed." : "."))});
    }

    auto answer_dialog_tool(QMainWindow *main_window, const json &arguments) -> json
    {
        const auto wanted =
            QString::fromStdString(arguments.at("button").get<std::string>()).trimmed();

        QWidget *dialog = QApplication::activeModalWidget();
        if (dialog == nullptr)
        {
            for (auto *window : visible_windows(main_window))
            {
                if (window != main_window && qobject_cast<QDialog *>(window) != nullptr)
                {
                    dialog = window;
                    break;
                }
            }
        }

        if (dialog == nullptr)
        {
            throw mcp_tool_error("No dialog is open.");
        }

        QList<QAbstractButton *> buttons;
        if (auto *message_box = qobject_cast<QMessageBox *>(dialog))
        {
            buttons = message_box->buttons();
        }
        else
        {
            buttons = dialog->findChildren<QAbstractButton *>();
        }

        std::vector<std::string> available;
        for (auto *button : buttons)
        {
            const auto text = plain_button_text(button->text());
            if (text.isEmpty() || !button->isVisible())
            {
                continue;
            }

            if (text.compare(wanted, Qt::CaseInsensitive) == 0)
            {
                if (!button->isEnabled())
                {
                    throw mcp_tool_error("Button '" + to_std(text) + "' is disabled.");
                }

                QPointer<QAbstractButton> guard(button);
                defer(main_window,
                    [guard, log = "MCP answered dialog '" + to_std(dialog->windowTitle()) +
                                  "' with '" + to_std(text) + "'."]() {
                        if (guard != nullptr)
                        {
                            SPDLOG_LOGGER_INFO(APP_LOGGER, "{}", log);
                            APP_LOGGER->flush();
                            guard->click();
                        }
                    });

                return json::array({text_content("Clicked '" + to_std(text) + "' in dialog '" +
                                                 to_std(dialog->windowTitle()) + "'.")});
            }

            available.push_back(to_std(text));
        }

        std::string message = "Dialog '" + to_std(dialog->windowTitle()) + "' has no button '" +
                              to_std(wanted) + "'. Available:";
        for (const auto &text : available)
        {
            message += " '" + text + "'";
        }

        throw mcp_tool_error(message);
    }

    /**
     * @brief interval of wait_for_idle's fallback check, for activity changes the application
     * does not announce; announced ones are reacted to right away.
     */
    constexpr auto IDLE_FALLBACK_POLL_INTERVAL = std::chrono::milliseconds(500);

    constexpr int DEFAULT_WAIT_TIMEOUT_MSEC = 10000;
    constexpr int MAX_WAIT_TIMEOUT_MSEC = 60000;

    auto describe_activity(const ui_activity &activity) -> json
    {
        return json{{"enumerating", activity.is_enumerating},
            {"device_operations", activity.pending_device_operations}};
    }

    /**
     * @return the object names of all pages, comma-separated. They do not change at runtime, so
     * the tool description carries them once instead of every state report.
     */
    auto page_names(const QStackedWidget *pages) -> std::string
    {
        std::string names;
        for (int index = 0; pages != nullptr && index < pages->count(); ++index)
        {
            names += (names.empty() ? "" : ", ") + to_std(pages->widget(index)->objectName());
        }

        return names;
    }

    /**
     * @param include_settings adds the application settings; rarely needed after an action, so
     * they are only sent on request.
     */
    auto ui_state(QMainWindow *main_window, const ui_access &access, const ui_activity &activity,
        bool include_settings) -> json
    {
        json state;
        state["window"] = {{"title", to_std(main_window->windowTitle())},
            {"width", main_window->width()}, {"height", main_window->height()},
            {"minimized", main_window->isMinimized()}};

        state["current_page"] = current_page_name(access.pages);

        state["busy"] = activity.is_busy();
        state["activity"] = describe_activity(activity);

        if (access.enumeration_status != nullptr)
        {
            state["enumeration_status"] = to_std(access.enumeration_status->text());
        }

        json lists = json::object();
        for (auto *list : main_window->findChildren<QListWidget *>())
        {
            if (list->isVisible() && !is_internal_widget(list))
            {
                lists[to_std(list->objectName())] = describe_widget(list);
            }
        }
        state["visible_lists"] = std::move(lists);

        auto dialogs = json::array();
        for (auto *window : visible_windows(main_window))
        {
            if (window != main_window)
            {
                dialogs.push_back(describe_dialog(window));
            }
        }
        state["dialogs"] = std::move(dialogs);

        if (include_settings)
        {
            json settings = app_settings_storage::instance().get();
            settings.erase("window");
            state["settings"] = std::move(settings);
        }

        return state;
    }

    /**
     * @brief one wait_for_idle call: answers once the application is idle, or fails after the
     * timeout. Deletes itself when done.
     *
     * The activity is checked on every announced change (and every IDLE_FALLBACK_POLL_INTERVAL),
     * always on the next event loop iteration: actions deferred by earlier calls (clicks) run
     * first, and a handler that ends one operation and starts the next is seen as a whole. An
     * idle result is confirmed by one more check an iteration later, which covers follow-up work
     * an operation queues as it completes (e.g. a list refresh). A wait whose client went away
     * stops.
     */
    class idle_wait : public QObject
    {
    public:
        struct options
        {
            int timeout_msec = DEFAULT_WAIT_TIMEOUT_MSEC;
            bool include_settings = false;

            /**
             * @brief a device enumeration searches the network and can take long; after a
             * socket toggle, only the device operations matter.
             */
            bool is_enumeration_ignored = false;
        };

        idle_wait(
            QMainWindow *main_window, ui_access access, mcp_completion complete, options settings)
            : QObject(main_window)
            , m_main_window(main_window)
            , m_access(std::move(access))
            , m_complete(std::move(complete))
            , m_options(settings)
        {
            setObjectName(QStringLiteral("mcp_wait_for_idle"));
            m_elapsed.start();

            if (m_access.activity_changes != nullptr)
            {
                QObject::connect(m_access.activity_changes, &ui_activity_notifier::changed, this,
                    [this]() { schedule_check(); });
            }

            auto *fallback = new QTimer(this);
            fallback->setInterval(IDLE_FALLBACK_POLL_INTERVAL);
            QObject::connect(fallback, &QTimer::timeout, this, [this]() { schedule_check(); });
            fallback->start();

            /**
             * So that a timeout is reported on time also when nothing changes.
             */
            QTimer::singleShot(m_options.timeout_msec, this, [this]() { schedule_check(); });

            schedule_check();
        }

    private:
        QMainWindow *m_main_window;
        ui_access m_access;
        mcp_completion m_complete;
        options m_options;
        QElapsedTimer m_elapsed;
        bool m_is_check_scheduled = false;
        bool m_was_idle = false;
        bool m_is_done = false;

        auto schedule_check() -> void
        {
            if (m_is_check_scheduled || m_is_done)
            {
                return;
            }

            m_is_check_scheduled = true;
            QTimer::singleShot(0, this, [this]() {
                m_is_check_scheduled = false;
                check();
            });
        }

        [[nodiscard]] auto is_busy(const ui_activity &activity) const -> bool
        {
            return m_options.is_enumeration_ignored ? activity.pending_device_operations > 0
                                                    : activity.is_busy();
        }

        auto check() -> void
        {
            if (m_is_done)
            {
                return;
            }

            if (m_complete.is_abandoned())
            {
                SPDLOG_LOGGER_DEBUG(APP_LOGGER, "MCP wait_for_idle stops, its client went away.");
                finish();
                return;
            }

            const auto current = m_access.activity();
            if (!is_busy(current))
            {
                if (!m_was_idle)
                {
                    m_was_idle = true;
                    schedule_check();
                    return;
                }

                finish();
                m_complete([main_window = m_main_window, access = m_access, current,
                               waited_msec = m_elapsed.elapsed(),
                               include_settings = m_options.include_settings]() {
                    return json_content(json{{"idle", true}, {"waited_ms", waited_msec},
                        {"state", ui_state(main_window, access, current, include_settings)}});
                });
                return;
            }

            m_was_idle = false;

            /**
             * An idle application still gets its confirming check, also with a timeout of 0.
             */
            if (m_elapsed.elapsed() >= m_options.timeout_msec)
            {
                finish();
                m_complete([current, timeout_msec = m_options.timeout_msec]() -> json {
                    throw mcp_tool_error("The application is still busy after " +
                                         std::to_string(timeout_msec) +
                                         " ms: " + describe_activity(current).dump() +
                                         ". Call wait_for_idle again or inspect get_ui_state.");
                });
            }
        }

        auto finish() -> void
        {
            m_is_done = true;
            deleteLater();
        }
    };

    auto wait_for_idle_tool(QMainWindow *main_window, const ui_access &access,
        const json &arguments, const mcp_completion &complete) -> void
    {
        idle_wait::options settings;
        settings.timeout_msec =
            std::clamp(optional_int(arguments, "timeout_ms").value_or(DEFAULT_WAIT_TIMEOUT_MSEC), 0,
                MAX_WAIT_TIMEOUT_MSEC);
        settings.include_settings = arguments.value("include_settings", false);
        settings.is_enumeration_ignored = arguments.value("ignore_enumeration", false);

        new idle_wait(main_window, access, complete, settings);
    }

    auto list_widgets_tool(
        QMainWindow *main_window, const QStackedWidget *pages, const json &arguments) -> json
    {
        const bool include_hidden = arguments.value("include_hidden", false);
        const describe_options options{arguments.value("include_geometry", false)};

        auto windows = json::array();
        for (auto *window : visible_windows(main_window))
        {
            auto widgets = json::array();
            for (auto *widget : window->findChildren<QWidget *>())
            {
                if (is_internal_widget(widget) || !is_interesting_widget(widget) ||
                    hosting_list(widget) != nullptr)
                {
                    continue;
                }

                if (!include_hidden && !widget->isVisible())
                {
                    continue;
                }

                widgets.push_back(describe_widget(widget, options));
            }

            json description{{"window", to_std(window->objectName())},
                {"title", to_std(window->windowTitle())}, {"widgets", std::move(widgets)}};
            if (window == main_window)
            {
                description["current_page"] = current_page_name(pages);
            }

            windows.push_back(std::move(description));
        }

        return json_content(windows);
    }

    constexpr int MIN_SCREENSHOT_WIDTH = 32;

    auto screenshot_tool(QMainWindow *main_window, const json &arguments) -> json
    {
        QWidget *widget = nullptr;
        if (const auto name = optional_string(arguments, "widget"); name.has_value())
        {
            widget = find_named_widget(name.value());
        }
        else if (auto *modal = QApplication::activeModalWidget())
        {
            widget = modal;
        }
        else
        {
            widget = main_window;
        }

        /**
         * Grab the widget's area from its window: grabbing a child directly leaves out the
         * background its ancestors paint (e.g. the dark theme), which misrepresents the screen.
         */
        auto *window = widget->window();
        QImage image =
            window->grab(QRect(widget->mapTo(window, QPoint(0, 0)), widget->size())).toImage();
        const QSize captured_size = image.size();

        /**
         * @brief the grab has the screen's physical pixels: with display scaling of 200% that is
         * four times the pixels of the logical size, which adds nothing for reading the UI but
         * costs the model a lot. Logical size is the default; max_width shrinks further.
         */
        QSize size = arguments.value("native_resolution", false) ? captured_size : widget->size();
        if (const auto max_width = optional_int(arguments, "max_width"); max_width.has_value())
        {
            if (max_width.value() < MIN_SCREENSHOT_WIDTH)
            {
                throw mcp_tool_error(
                    "'max_width' must be at least " + std::to_string(MIN_SCREENSHOT_WIDTH) + ".");
            }

            if (size.width() > max_width.value())
            {
                size = QSize(max_width.value(),
                    std::max(1, size.height() * max_width.value() / size.width()));
            }
        }

        if (size != captured_size)
        {
            image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }

        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG"))
        {
            throw mcp_tool_error("Failed encoding the screenshot.");
        }

        /**
         * Message boxes have no object name, so their title identifies them instead.
         */
        const auto label =
            widget->objectName().isEmpty() ? widget->windowTitle() : widget->objectName();

        return json::array({
            {{"type", "image"}, {"data", png.toBase64().toStdString()}, {"mimeType", "image/png"}},
            text_content("Screenshot of '" + to_std(label) + "', " + std::to_string(image.width()) +
                         "x" + std::to_string(image.height()) + " px (captured at " +
                         std::to_string(captured_size.width()) + "x" +
                         std::to_string(captured_size.height()) + ")."),
        });
    }

    auto target_schema_properties() -> json
    {
        return json{
            {"widget", {{"type", "string"},
                           {"description", "Object name of the widget, as listed by list_widgets. "
                                           "Combined with list + row it names a widget inside that "
                                           "row (e.g. configurable_reset_button)."}}},
            {"list", {{"type", "string"},
                         {"description", "Object name of a list widget, e.g. "
                                         "power_strip_list_widget or socket_list_widget."}}},
            {"row", {{"type", "integer"}, {"minimum", 0},
                        {"description", "Zero-based row of the list, see get_ui_state."}}},
            {"id", {{"type", "string"},
                       {"description", "Instead of row: the id of the device a row of "
                                       "power_strip_list_widget shows, see get_ui_state. Stays "
                                       "valid when a refresh reorders the list."}}},
        };
    }

    /**
     * @brief MCP annotations of a tool that only reads the user interface.
     */
    auto reading_tool(const char *title) -> json
    {
        return json{{"title", title}, {"readOnlyHint", true}, {"openWorldHint", false}};
    }

    /**
     * @brief MCP annotations of a tool that acts like the user. Such actions are never
     * idempotent (a second click toggles a socket back) and may be destructive (deleting a
     * device, overwriting a field); reaching_devices tells clients that an action can reach the
     * power strips, and thereby real mains power.
     */
    auto acting_tool(const char *title, bool reaching_devices) -> json
    {
        return json{{"title", title}, {"readOnlyHint", false}, {"destructiveHint", true},
            {"idempotentHint", false}, {"openWorldHint", reaching_devices}};
    }

    auto annotated(mcp_tool tool, json annotations) -> mcp_tool
    {
        tool.annotations = std::move(annotations);
        return tool;
    }
} // namespace

auto register_ui_tools(mcp_server &server, QMainWindow *main_window, ui_access access) -> void
{
    auto bind = [main_window](json (*tool)(QMainWindow *, const json &)) {
        return [main_window, tool](const json &arguments) { return tool(main_window, arguments); };
    };

    const json include_settings_schema = {{"type", "boolean"},
        {"description", "Also return the application settings (sokketter-ui.json), default "
                        "false."}};

    server.register_tool(annotated(
        {"get_ui_state",
            "Returns the application state as a user would see it: the current page (one of: " +
                page_names(access.pages) +
                "), the rows of the visible lists (power strips with connection state, sockets "
                "with "
                "power state), whether the application is busy (device enumeration or device "
                "operations running) and open dialogs.",
            {{"type", "object"}, {"properties", {{"include_settings", include_settings_schema}}}},
            [main_window, access](const json &arguments) {
                return json_content(ui_state(main_window, access, access.activity(),
                    arguments.value("include_settings", false)));
            }},
        reading_tool("Get UI state")));

    server.register_tool(annotated(
        {"wait_for_idle",
            "Waits until the application has settled: no device enumeration and no device "
            "operation (socket toggle, state read, authentication, timed reset) running. Returns "
            "the resulting UI state, as get_ui_state does. Call it after click, set_text and "
            "answer_dialog instead of sleeping. Fails with the remaining activity if the "
            "application is still busy after timeout_ms.",
            {{"type", "object"},
                {"properties",
                    {{"timeout_ms",
                         {{"type", "integer"}, {"minimum", 0}, {"maximum", MAX_WAIT_TIMEOUT_MSEC},
                             {"description", "How long to wait at most, default 10000."}}},
                        {"ignore_enumeration",
                            {{"type", "boolean"},
                                {"description",
                                    "Wait for device operations only, not for a device enumeration "
                                    "(a network search can take long), e.g. after toggling a "
                                    "socket; default false. The returned state still reports "
                                    "it."}}},
                        {"include_settings", include_settings_schema}}}},
            nullptr,
            [main_window, access](const json &arguments, mcp_completion complete) {
                wait_for_idle_tool(main_window, access, arguments, complete);
            }},
        reading_tool("Wait for idle")));

    server.register_tool(annotated(
        {"list_widgets",
            "Lists the readable and interactive widgets (labels, clickable labels, buttons, "
            "checkboxes, radio buttons, text fields, lists) of every open window with their object "
            "names, texts and states. Use the names with click and set_text.",
            {{"type", "object"},
                {"properties",
                    {{"include_hidden",
                         {{"type", "boolean"},
                             {"description",
                                 "Also list widgets of the pages that are not shown."}}},
                        {"include_geometry",
                            {{"type", "boolean"},
                                {"description",
                                    "Also report each widget's position and size within "
                                    "its window (logical pixels), for layout checks."}}}}}},
            [main_window, pages = access.pages](const json &arguments) {
                return list_widgets_tool(main_window, pages, arguments);
            }},
        reading_tool("List widgets")));

    auto click_properties = target_schema_properties();
    click_properties["double_click"] = {{"type", "boolean"},
        {"description", "Double-click instead of a single click (socket rows when the "
                        "'Double click' socket activation setting is selected)."}};

    server.register_tool(annotated(
        {"click",
            "Clicks a widget (button, checkbox, radio button, clickable label such as "
            "settings_back_label or power_strip_list_refresh_label) or a list row (open a power "
            "strip, toggle a socket). Give 'widget', or 'list' + 'row' (or 'list' + 'id' for a "
            "power strip), or a widget together with its row for a widget inside a row. Answers "
            "once the click ran, and tells if it opened a dialog. The checks "
            "run again right before the click: a click that a dialog, a page change or a running "
            "action now blocks is not performed and reported as an error. Clicking a socket row "
            "switches real mains power.",
            {{"type", "object"}, {"properties", click_properties}}, nullptr,
            [main_window](const json &arguments, mcp_completion complete) {
                click_tool(main_window, arguments, complete);
            }},
        acting_tool("Click", true)));

    auto set_text_properties = target_schema_properties();
    set_text_properties["text"] = {
        {"type", "string"}, {"description", "New content of the text field."}};
    set_text_properties["submit"] = {
        {"type", "boolean"}, {"description", "Press Enter afterwards (e.g. to log in)."}};

    server.register_tool(annotated(
        {"set_text",
            "Replaces the content of a text field as if typed by the user, e.g. "
            "authentication_password_line_edit or, with list + row, the fields of the device "
            "configuration form (device_name_line_edit, socket_name_line_edit, ...). Use submit to "
            "apply settings_mcp_server_port_line_edit; changing the MCP port restarts this server "
            "on "
            "the new port.",
            {{"type", "object"}, {"properties", set_text_properties},
                {"required", json::array({"text"})}},
            [](const json &arguments) { return set_text_tool(arguments); }},
        acting_tool("Set text", true)));

    server.register_tool(annotated(
        {"answer_dialog",
            "Clicks a button of the open dialog (e.g. 'Yes' or 'No' of a confirmation, 'OK' of the "
            "license dialog). get_ui_state lists open dialogs and their buttons.",
            {{"type", "object"},
                {"properties",
                    {{"button",
                        {{"type", "string"}, {"description", "Button text, case-insensitive."}}}}},
                {"required", json::array({"button"})}},
            bind(answer_dialog_tool)},
        acting_tool("Answer dialog", false)));

    server.register_tool(annotated(
        {"screenshot",
            "Takes a PNG screenshot of the main window (or of the open modal dialog, or of a named "
            "widget), at the window's logical size regardless of display scaling.",
            {{"type", "object"},
                {"properties",
                    {{"widget", {{"type", "string"},
                                    {"description", "Object name of the widget to capture."}}},
                        {"max_width",
                            {{"type", "integer"}, {"minimum", MIN_SCREENSHOT_WIDTH},
                                {"description", "Scales the image down to at most this width, "
                                                "keeping the aspect ratio."}}},
                        {"native_resolution",
                            {{"type", "boolean"},
                                {"description", "Keep the screen's physical pixels (larger on "
                                                "scaled displays), default false."}}}}}},
            bind(screenshot_tool)},
        reading_tool("Screenshot")));
}
