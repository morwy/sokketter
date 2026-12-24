#include <mcp_ui_actions.h>

#include <app_logger.h>
#include <mcp_ui_describe.h>
#include <mcp_ui_targets.h>

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <functional>
#include <string>
#include <vector>

namespace mcp_ui {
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
} // namespace mcp_ui
