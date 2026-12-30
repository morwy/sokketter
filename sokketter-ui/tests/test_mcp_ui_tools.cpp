#include <ClickableLabel.h>
#include <Header2Label.h>
#include <PowerStripListItem.h>
#include <SocketListItem.h>
#include <mcp_server.h>
#include <mcp_test_client.h>
#include <mcp_ui_tools.h>

#include <gtest/gtest.h>

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using namespace mcp_test;

namespace {
    /**
     * @brief a small stand-in for the application's main window: two pages, the application's
     * own list row widgets, a confirmation dialog and text fields. Records what the tools made it
     * do.
     */
    class test_window : public QMainWindow
    {
    public:
        QStackedWidget *pages = nullptr;
        QLabel *status = nullptr;
        QWidget *list_page = nullptr;
        QWidget *socket_page = nullptr;
        QListWidget *devices = nullptr;
        QListWidget *sockets = nullptr;
        QPushButton *disabled_button = nullptr;
        QLineEdit *name_edit = nullptr;
        QLineEdit *password_edit = nullptr;
        QLineEdit *read_only_edit = nullptr;

        ui_activity activity;
        ui_activity_notifier activity_changes;
        std::vector<std::string> events;

        /**
         * @brief changes the activity and announces it, as the application does.
         */
        auto set_activity(const ui_activity &changed) -> void
        {
            activity = changed;
            emit activity_changes.changed();
        }

        test_window()
        {
            setObjectName("MainWindow");
            setWindowTitle("test window");
            resize(480, 640);

            auto *central = new QWidget(this);
            auto *layout = new QVBoxLayout(central);
            status = new QLabel(central);
            status->setObjectName("status_label");
            layout->addWidget(status);
            pages = new QStackedWidget(central);
            pages->setObjectName("pages");
            layout->addWidget(pages);
            setCentralWidget(central);

            list_page = add_page("list_page");
            devices = add_list(list_page, "device_list");
            QObject::connect(
                devices, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
                    const auto *row = qobject_cast<PowerStripListItem *>(devices->itemWidget(item));
                    events.push_back("opened " + row->info().id);
                });
            set_devices({"A", "B", "C"});

            QObject::connect(
                add_button(list_page, "ask_button", "Ask"), &QPushButton::clicked, this, [this]() {
                    const auto answer =
                        QMessageBox::question(this, "Question", "Delete everything?");
                    events.push_back(answer == QMessageBox::Yes ? "answered yes" : "answered no");
                });
            QObject::connect(add_button(list_page, "next_button", "Next"), &QPushButton::clicked,
                this, [this]() {
                    events.push_back("next");
                    pages->setCurrentWidget(socket_page);
                });
            disabled_button = add_button(list_page, "disabled_button", "Disabled");
            disabled_button->setEnabled(false);

            auto *refresh_label = new ClickableLabel(list_page);
            refresh_label->setObjectName("refresh_label");
            refresh_label->setText("Refresh");
            list_page->layout()->addWidget(refresh_label);
            QObject::connect(refresh_label, &ClickableLabel::clicked, this,
                [this]() { events.push_back("refreshed"); });

            name_edit = add_line_edit(list_page, "name_edit");
            QObject::connect(name_edit, &QLineEdit::returnPressed, this,
                [this]() { events.push_back("submitted " + name_edit->text().toStdString()); });
            password_edit = add_line_edit(list_page, "password_edit");
            password_edit->setEchoMode(QLineEdit::Password);
            read_only_edit = add_line_edit(list_page, "read_only_edit");
            read_only_edit->setReadOnly(true);

            socket_page = add_page("socket_page");
            sockets = add_list(socket_page, "socket_list");
            sokketter::power_strip_info power_strip;
            power_strip.id = "A";
            power_strip.settings.name = "Alpha";
            for (size_t index = 0; index < 2; ++index)
            {
                sokketter::socket_configuration socket;
                socket.name = "Socket " + std::to_string(index + 1);
                auto *item = new QListWidgetItem(sockets);
                auto *row = new SocketListItem(power_strip, socket, index);
                item->setSizeHint(row->sizeHint());
                sockets->setItemWidget(item, row);
            }
            QObject::connect(
                sockets, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
                    const auto *row = qobject_cast<SocketListItem *>(sockets->itemWidget(item));
                    events.push_back("toggled " + std::to_string(row->socket_index()));
                });
            add_form_list(socket_page);
            QObject::connect(add_button(socket_page, "back_button", "Back"), &QPushButton::clicked,
                this, [this]() {
                    events.push_back("back");
                    pages->setCurrentWidget(list_page);
                });

            pages->setCurrentWidget(list_page);
        }

        /**
         * @brief rebuilds the device list with the given ids in this order, as a refresh does.
         */
        auto set_devices(const std::vector<std::string> &ids) -> void
        {
            devices->clear();
            for (const auto &id : ids)
            {
                sokketter::power_strip_info info;
                info.id = id;
                info.settings.name = "Device " + id;
                auto *item = new QListWidgetItem(devices);
                auto *row = new PowerStripListItem(info);
                item->setSizeHint(row->sizeHint());
                devices->setItemWidget(item, row);
            }
        }

    private:
        auto add_page(const char *name) -> QWidget *
        {
            auto *page = new QWidget(pages);
            page->setObjectName(name);
            new QVBoxLayout(page);
            pages->addWidget(page);
            return page;
        }

        static auto add_list(QWidget *page, const char *name) -> QListWidget *
        {
            auto *list = new QListWidget(page);
            list->setObjectName(name);
            page->layout()->addWidget(list);
            return list;
        }

        /**
         * @brief a list with one form row, laid out like the device configuration forms: a
         * header, a captioned field, a clickable label and a trailing hint.
         */
        static auto add_form_list(QWidget *page) -> void
        {
            auto *list = add_list(page, "form_list");
            auto *form = new QWidget();
            form->setObjectName("form_row");
            auto *layout = new QVBoxLayout(form);

            auto *title = new Header2Label(form);
            title->setText("Socket 1");
            layout->addWidget(title);
            auto *caption = new QLabel("Name", form);
            layout->addWidget(caption);
            auto *name = new QLineEdit("Lamp", form);
            name->setObjectName("form_name_edit");
            layout->addWidget(name);
            auto *remove = new ClickableLabel(form);
            remove->setObjectName("form_remove_label");
            remove->setText("Remove");
            layout->addWidget(remove);
            layout->addWidget(new QLabel("Changes apply on save.", form));

            auto *item = new QListWidgetItem(list);
            item->setSizeHint(form->sizeHint());
            list->setItemWidget(item, form);
        }

        static auto add_button(QWidget *page, const char *name, const char *text) -> QPushButton *
        {
            auto *button = new QPushButton(text, page);
            button->setObjectName(name);
            page->layout()->addWidget(button);
            return button;
        }

        static auto add_line_edit(QWidget *page, const char *name) -> QLineEdit *
        {
            auto *line_edit = new QLineEdit(page);
            line_edit->setObjectName(name);
            page->layout()->addWidget(line_edit);
            return line_edit;
        }
    };

    struct tool_result
    {
        bool is_error = true;
        std::string text;
        json content;

        /**
         * @return the text content parsed as JSON (state reports, widget lists).
         */
        [[nodiscard]] auto as_json() const -> json
        {
            return json::parse(text);
        }
    };

    auto to_tool_result(const json &response) -> tool_result
    {
        tool_result result;
        if (!response.contains("result"))
        {
            result.text = response.dump();
            return result;
        }

        result.is_error = response["result"].value("isError", false);
        result.content = response["result"]["content"];
        for (const auto &item : result.content)
        {
            if (item.value("type", "") == "text")
            {
                result.text = item["text"].get<std::string>();
            }
        }

        return result;
    }

    auto call_tool(test_client &client, const std::string &tool, const json &arguments = {})
        -> tool_result
    {
        static int id = 0;
        return to_tool_result(
            client.call(make_call(++id, tool, arguments.is_null() ? json::object() : arguments)));
    }

    /**
     * @brief a batch runs its calls one after another within one event loop iteration, so that
     * the deferred click of a first call runs only after the later calls of the batch: the way to
     * change the UI between the moment a click is checked and the moment it runs.
     */
    auto call_batch(test_client &client, const std::vector<std::pair<std::string, json>> &calls)
        -> std::vector<tool_result>
    {
        auto batch = json::array();
        for (size_t index = 0; index < calls.size(); ++index)
        {
            batch.push_back(make_call(static_cast<int>(index) + 1, calls[index].first,
                calls[index].second.is_null() ? json::object() : calls[index].second));
        }

        std::vector<tool_result> results;
        for (const auto &response : client.call(batch))
        {
            results.push_back(to_tool_result(response));
        }

        return results;
    }

    auto starts_with(const std::string &text, const std::string &prefix) -> bool
    {
        return text.rfind(prefix, 0) == 0;
    }
} // namespace

class mcp_ui_tools_test : public ::testing::Test
{
protected:
    /**
     * @attention declared before the server, so that the server, whose tools refer to the window,
     * is destroyed first.
     */
    test_window m_window;
    mcp_server m_server;
    uint16_t m_port = 0;

    auto SetUp() -> void override
    {
        m_window.show();

        register_ui_tools(m_server, &m_window,
            ui_access{m_window.pages, m_window.status, [this]() { return m_window.activity; },
                &m_window.activity_changes});

        /**
         * @brief test-only tools that change the UI in the middle of a batch.
         */
        m_server.register_tool({"reverse_devices", "Lists the devices in reverse order.",
            {{"type", "object"}}, [this](const json &) {
                m_window.set_devices({"C", "B", "A"});
                return text_content("reversed");
            }});
        m_server.register_tool({"drop_device_a", "Removes device A from the list.",
            {{"type", "object"}}, [this](const json &) {
                m_window.set_devices({"B", "C"});
                return text_content("dropped");
            }});

        ASSERT_TRUE(m_server.start(0)) << m_server.error_string().toStdString();
        m_port = m_server.port();
    }
};

TEST_F(mcp_ui_tools_test, state_reports_page_rows_and_activity)
{
    m_window.status->setText("Searching...");
    m_window.activity = {true, 2};

    const auto state = run_client([port = m_port]() {
        test_client client(port);
        return call_tool(client, "get_ui_state");
    });

    ASSERT_FALSE(state.is_error) << state.text;
    const auto parsed = state.as_json();
    EXPECT_EQ(parsed["current_page"], "list_page");
    EXPECT_EQ(parsed["enumeration_status"], "Searching...");
    EXPECT_TRUE(parsed["busy"].get<bool>());
    EXPECT_EQ(parsed["activity"]["device_operations"], 2);
    EXPECT_TRUE(parsed["dialogs"].empty());
    EXPECT_FALSE(parsed.contains("settings"));

    const auto &rows = parsed["visible_lists"]["device_list"]["rows"];
    ASSERT_EQ(rows.size(), 3U) << parsed.dump();
    EXPECT_EQ(rows[0]["id"], "A");
    EXPECT_EQ(rows[2]["name"], "Device C");

    /**
     * Lists of other pages are not visible.
     */
    EXPECT_FALSE(parsed["visible_lists"].contains("socket_list"));
}

TEST_F(mcp_ui_tools_test, form_rows_are_summarized_by_title_fields_and_controls)
{
    m_window.pages->setCurrentWidget(m_window.socket_page);

    const auto state = run_client([port = m_port]() {
        test_client client(port);
        return call_tool(client, "get_ui_state");
    });

    ASSERT_FALSE(state.is_error) << state.text;
    const auto parsed = state.as_json();
    const auto &rows = parsed["visible_lists"]["form_list"]["rows"];
    ASSERT_EQ(rows.size(), 1U) << parsed.dump();

    const auto &form = rows[0];
    EXPECT_EQ(form["kind"], "QWidget");
    EXPECT_EQ(form["title"], "Socket 1") << form.dump();
    ASSERT_EQ(form["fields"].size(), 1U) << form.dump();
    EXPECT_EQ(form["fields"][0]["name"], "form_name_edit");
    EXPECT_EQ(form["fields"][0]["label"], "Name");
    EXPECT_EQ(form["fields"][0]["value"], "Lamp");
    ASSERT_EQ(form["controls"].size(), 1U) << form.dump();
    EXPECT_EQ(form["controls"][0]["name"], "form_remove_label");
    EXPECT_EQ(form["controls"][0]["clickable"], true);
    EXPECT_EQ(form["texts"], json::array({"Changes apply on save."})) << form.dump();
}

TEST_F(mcp_ui_tools_test, tools_tell_clients_which_ones_only_read)
{
    const auto response =
        run_client([port = m_port]() { return test_client(port).call(make_rpc(1, "tools/list")); });

    std::map<std::string, json> annotations;
    std::map<std::string, std::string> titles;
    for (const auto &tool : response["result"]["tools"])
    {
        annotations[tool["name"]] = tool.value("annotations", json());
        titles[tool["name"]] = tool.value("title", "");
    }

    /**
     * The test's own helper tools (reverse_devices, drop_device_a) carry no annotations.
     */
    for (const auto *name : {"get_ui_state", "wait_for_idle", "list_widgets", "screenshot", "click",
             "set_text", "answer_dialog"})
    {
        EXPECT_FALSE(titles[name].empty()) << name;
    }

    for (const auto *name : {"get_ui_state", "wait_for_idle", "list_widgets", "screenshot"})
    {
        EXPECT_EQ(annotations[name].value("readOnlyHint", false), true) << name;
    }

    for (const auto *name : {"click", "set_text", "answer_dialog"})
    {
        EXPECT_EQ(annotations[name].value("readOnlyHint", true), false) << name;
        EXPECT_EQ(annotations[name].value("destructiveHint", false), true) << name;
        EXPECT_EQ(annotations[name].value("idempotentHint", true), false) << name;
    }

    /**
     * A click can switch a socket, so it reaches beyond the application.
     */
    EXPECT_EQ(annotations["click"].value("openWorldHint", false), true);
    EXPECT_EQ(annotations["answer_dialog"].value("openWorldHint", true), false);
}

TEST_F(mcp_ui_tools_test, list_widgets_reports_the_current_page_unless_asked_for_more)
{
    const auto [visible, all, geometry] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "list_widgets").as_json();
        auto second = call_tool(client, "list_widgets", {{"include_hidden", true}}).as_json();
        auto third = call_tool(client, "list_widgets", {{"include_geometry", true}}).as_json();
        return std::make_tuple(first, second, third);
    });

    const auto names_of = [](const json &windows) {
        std::vector<std::string> names;
        for (const auto &widget : windows[0]["widgets"])
        {
            names.push_back(widget.value("name", ""));
        }

        return names;
    };
    const auto contains = [](const std::vector<std::string> &names, const std::string &name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };

    EXPECT_TRUE(contains(names_of(visible), "ask_button"));
    EXPECT_TRUE(contains(names_of(visible), "refresh_label"));
    EXPECT_FALSE(contains(names_of(visible), "back_button"));
    EXPECT_TRUE(contains(names_of(all), "back_button"));
    EXPECT_FALSE(visible[0]["widgets"][0].contains("geometry"));
    EXPECT_TRUE(geometry[0]["widgets"][0].contains("geometry")) << geometry.dump();
}

TEST_F(mcp_ui_tools_test, click_runs_the_action_and_answers_afterwards)
{
    const auto [button, label] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "click", {{"widget", "refresh_label"}});
        auto second = call_tool(client, "click", {{"widget", "next_button"}});
        return std::make_pair(first, second);
    });

    EXPECT_FALSE(button.is_error) << button.text;
    EXPECT_FALSE(label.is_error) << label.text;
    EXPECT_EQ(m_window.events, (std::vector<std::string>{"refreshed", "next"}));
    EXPECT_EQ(m_window.pages->currentWidget(), m_window.socket_page);
}

TEST_F(mcp_ui_tools_test, click_refuses_what_a_user_could_not_click)
{
    const auto results = run_client([port = m_port]() {
        test_client client(port);
        std::vector<tool_result> result;
        result.push_back(call_tool(client, "click", {{"widget", "back_button"}}));
        result.push_back(call_tool(client, "click", {{"widget", "disabled_button"}}));
        result.push_back(call_tool(client, "click", {{"widget", "no_such_widget"}}));
        result.push_back(
            call_tool(client, "click", {{"widget", "next_button"}, {"doubleclick", true}}));
        return result;
    });

    ASSERT_EQ(results.size(), 4U);
    for (const auto &result : results)
    {
        EXPECT_TRUE(result.is_error) << result.text;
    }

    EXPECT_EQ(results[0].text, "Widget 'back_button' is on page 'socket_page', the current page is "
                               "'list_page'.");
    EXPECT_EQ(results[1].text, "Widget 'disabled_button' is disabled.");
    EXPECT_TRUE(starts_with(results[3].text, "Unknown argument 'doubleclick'")) << results[3].text;
    EXPECT_TRUE(m_window.events.empty());
}

TEST_F(mcp_ui_tools_test, dialogs_are_reported_block_the_window_and_can_be_answered)
{
    const auto results = run_client([port = m_port]() {
        test_client client(port);
        std::vector<tool_result> result;
        result.push_back(call_tool(client, "click", {{"widget", "ask_button"}}));
        result.push_back(call_tool(client, "get_ui_state"));
        result.push_back(call_tool(client, "click", {{"widget", "next_button"}}));
        result.push_back(call_tool(client, "answer_dialog", {{"button", "Maybe"}}));
        result.push_back(call_tool(client, "answer_dialog", {{"button", "no"}}));
        result.push_back(call_tool(client, "wait_for_idle"));
        return result;
    });

    /**
     * macOS drops the title of message boxes, so there the dialog is named by its text.
     */
#ifdef Q_OS_MACOS
    const std::string title;
    const std::string label = "Delete everything?";
#else
    const std::string title = "Question";
    const std::string label = title;
#endif

    ASSERT_EQ(results.size(), 6U);
    EXPECT_FALSE(results[0].is_error) << results[0].text;
    EXPECT_NE(results[0].text.find("The dialog '" + label + "' is open now"), std::string::npos)
        << results[0].text;

    const auto dialogs = results[1].as_json()["dialogs"];
    ASSERT_EQ(dialogs.size(), 1U) << dialogs.dump();
    EXPECT_EQ(dialogs[0]["title"], title);
    EXPECT_EQ(dialogs[0]["text"], "Delete everything?");

    EXPECT_TRUE(results[2].is_error);
    EXPECT_TRUE(starts_with(results[2].text, "A modal dialog ('" + label + "') is open"))
        << results[2].text;
    EXPECT_TRUE(results[3].is_error);
    EXPECT_FALSE(results[4].is_error) << results[4].text;
    EXPECT_TRUE(results[5].as_json()["state"]["dialogs"].empty()) << results[5].text;

    EXPECT_EQ(m_window.events, (std::vector<std::string>{"answered no"}));
}

TEST_F(mcp_ui_tools_test, tooltips_and_menus_are_not_reported_as_dialogs)
{
    QToolTip::showText(m_window.mapToGlobal(QPoint(10, 10)), "A tooltip", &m_window);
    QMenu menu(&m_window);
    menu.addAction("An action");
    menu.popup(m_window.mapToGlobal(QPoint(20, 20)));

    /**
     * Makes sure the test shows what it means to: both are visible top-level windows.
     */
    std::vector<Qt::WindowType> transient_windows;
    for (const auto *widget : QApplication::topLevelWidgets())
    {
        if (widget->isVisible() && widget != &m_window)
        {
            transient_windows.push_back(widget->windowType());
        }
    }
    ASSERT_NE(std::find(transient_windows.begin(), transient_windows.end(), Qt::ToolTip),
        transient_windows.end());
    ASSERT_NE(std::find(transient_windows.begin(), transient_windows.end(), Qt::Popup),
        transient_windows.end());

    const auto [state, widgets, answer] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "get_ui_state");
        auto second = call_tool(client, "list_widgets");
        auto third = call_tool(client, "answer_dialog", {{"button", "OK"}});
        return std::make_tuple(first, second, third);
    });

    menu.hide();
    QToolTip::hideText();

    EXPECT_TRUE(state.as_json()["dialogs"].empty()) << state.text;
    EXPECT_EQ(widgets.as_json().size(), 1U) << widgets.text;
    EXPECT_TRUE(answer.is_error);
    EXPECT_EQ(answer.text, "No dialog is open.");
}

TEST_F(mcp_ui_tools_test, widgets_of_owned_dialogs_are_found_once)
{
    /**
     * A non-modal dialog owned by the main window, like the license dialog: its widgets are
     * children of the main window as well as of a top-level window of their own.
     */
    QDialog dialog(&m_window);
    dialog.setObjectName("owned_dialog");
    dialog.setWindowTitle("Owned");
    auto *layout = new QVBoxLayout(&dialog);
    auto *ok_button = new QPushButton("OK", &dialog);
    ok_button->setObjectName("dialog_ok_button");
    layout->addWidget(ok_button);
    QObject::connect(ok_button, &QPushButton::clicked, &m_window,
        [this]() { m_window.events.push_back("dialog ok"); });
    dialog.show();

    const auto [clicked, screenshot, widgets] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "click", {{"widget", "dialog_ok_button"}});
        auto second = call_tool(client, "screenshot", {{"widget", "owned_dialog"}});
        auto third = call_tool(client, "list_widgets");
        return std::make_tuple(first, second, third);
    });

    dialog.hide();

    EXPECT_FALSE(clicked.is_error) << clicked.text;
    EXPECT_FALSE(screenshot.is_error) << screenshot.text;
    EXPECT_EQ(m_window.events, (std::vector<std::string>{"dialog ok"}));

    std::vector<std::string> listed_in;
    for (const auto &window : widgets.as_json())
    {
        for (const auto &widget : window["widgets"])
        {
            if (widget.value("name", "") == "dialog_ok_button")
            {
                listed_in.push_back(window["window"].get<std::string>());
            }
        }
    }

    EXPECT_EQ(listed_in, (std::vector<std::string>{"owned_dialog"})) << widgets.text;
}

TEST_F(mcp_ui_tools_test, clicks_are_checked_again_when_they_run)
{
    /**
     * Both clicks pass the check on arrival; the first one switches the page before the second
     * one runs.
     */
    const auto results = run_client([port = m_port]() {
        test_client client(port);
        return call_batch(client,
            {{"click", {{"widget", "next_button"}}}, {"click", {{"widget", "ask_button"}}}});
    });

    ASSERT_EQ(results.size(), 2U);
    EXPECT_FALSE(results[0].is_error) << results[0].text;
    EXPECT_TRUE(results[1].is_error);
    EXPECT_EQ(results[1].text, "The click was not performed: Widget 'ask_button' is on page "
                               "'list_page', the current page is 'socket_page'.");
    EXPECT_EQ(m_window.events, (std::vector<std::string>{"next"}));
}

TEST_F(mcp_ui_tools_test, row_clicks_follow_the_device_when_the_list_changes)
{
    const auto [reordered, dropped] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_batch(client, {{"click", {{"list", "device_list"}, {"row", 0}}},
                                            {"reverse_devices", json::object()}});
        auto second = call_batch(client,
            {{"click", {{"list", "device_list"}, {"row", 2}}}, {"drop_device_a", json::object()}});
        return std::make_pair(first, second);
    });

    /**
     * Row 0 showed device A when the click arrived; A is in row 2 once the click runs.
     */
    ASSERT_EQ(reordered.size(), 2U);
    EXPECT_FALSE(reordered[0].is_error) << reordered[0].text;
    EXPECT_EQ(reordered[0].text.find("Clicked row 2 of 'device_list'."), 0U) << reordered[0].text;

    ASSERT_EQ(dropped.size(), 2U);
    EXPECT_TRUE(dropped[0].is_error);
    EXPECT_EQ(dropped[0].text,
        "The click was not performed: The row showing power_strip:A is no longer listed.");

    EXPECT_EQ(m_window.events, (std::vector<std::string>{"opened A"}));
}

TEST_F(mcp_ui_tools_test, rows_are_addressed_by_id_or_strictly_by_number)
{
    const auto results = run_client([port = m_port]() {
        test_client client(port);
        std::vector<tool_result> result;
        result.push_back(call_tool(client, "click", {{"list", "device_list"}, {"id", "B"}}));
        result.push_back(call_tool(client, "click", {{"list", "device_list"}, {"row", 1.9}}));
        result.push_back(call_tool(client, "click", {{"list", "device_list"}, {"row", true}}));
        result.push_back(
            call_tool(client, "click", {{"list", "device_list"}, {"row", 4294967296ULL}}));
        result.push_back(call_tool(client, "click", {{"list", "device_list"}, {"row", 3}}));
        result.push_back(call_tool(client, "click", {{"list", "device_list"}, {"id", "Z"}}));
        result.push_back(call_tool(client, "click", {{"list", "device_list"}, {"row", 2.0}}));
        return result;
    });

    ASSERT_EQ(results.size(), 7U);
    EXPECT_FALSE(results[0].is_error) << results[0].text;
    EXPECT_EQ(results[1].text, "'row' must be an integer.");
    EXPECT_EQ(results[2].text, "'row' must be an integer.");
    EXPECT_EQ(results[3].text, "'row' is out of range.");
    EXPECT_EQ(results[4].text, "Row 3 is out of range, list 'device_list' has 3 rows.");
    EXPECT_TRUE(results[5].is_error);
    EXPECT_FALSE(results[6].is_error) << results[6].text;
    EXPECT_EQ(m_window.events, (std::vector<std::string>{"opened B", "opened C"}));
}

TEST_F(mcp_ui_tools_test, busy_socket_rows_are_not_clicked)
{
    m_window.pages->setCurrentWidget(m_window.socket_page);
    m_window.sockets->itemWidget(m_window.sockets->item(1))->setEnabled(false);

    const auto [idle, busy] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "click", {{"list", "socket_list"}, {"row", 0}});
        auto second = call_tool(client, "click", {{"list", "socket_list"}, {"row", 1}});
        return std::make_pair(first, second);
    });

    EXPECT_FALSE(idle.is_error) << idle.text;
    EXPECT_TRUE(busy.is_error);
    EXPECT_NE(busy.text.find("an action on it is still in progress"), std::string::npos)
        << busy.text;
    EXPECT_EQ(m_window.events, (std::vector<std::string>{"toggled 0"}));
}

TEST_F(mcp_ui_tools_test, unreadable_socket_states_are_reported_unknown_not_off)
{
    m_window.pages->setCurrentWidget(m_window.socket_page);

    const auto socket_row = [this](int row) {
        return qobject_cast<SocketListItem *>(
            m_window.sockets->itemWidget(m_window.sockets->item(row)));
    };

    /**
     * A socket shown as on whose next read fails must not fall back to off: it may still be on.
     */
    socket_row(0)->set_state(true);
    socket_row(0)->set_state(std::nullopt);
    socket_row(1)->set_state(false);

    EXPECT_FALSE(socket_row(0)->state().has_value());
    EXPECT_EQ(socket_row(0)->findChild<QWidget *>("status_label")->toolTip(), "unknown");
    EXPECT_EQ(socket_row(1)->findChild<QWidget *>("status_label")->toolTip(), "powered off");

    const auto state = run_client([port = m_port]() {
        test_client client(port);
        return call_tool(client, "get_ui_state");
    });

    ASSERT_FALSE(state.is_error) << state.text;
    const auto parsed = state.as_json();
    const auto &rows = parsed["visible_lists"]["socket_list"]["rows"];
    ASSERT_EQ(rows.size(), 2U) << parsed.dump();
    EXPECT_TRUE(rows[0]["powered_on"].is_null()) << rows[0].dump();
    EXPECT_EQ(rows[1]["powered_on"], false) << rows[1].dump();
}

TEST_F(mcp_ui_tools_test, set_text_types_submits_and_masks_passwords)
{
    const auto results = run_client([port = m_port]() {
        test_client client(port);
        std::vector<tool_result> result;
        result.push_back(call_tool(
            client, "set_text", {{"widget", "name_edit"}, {"text", "hello"}, {"submit", true}}));
        result.push_back(
            call_tool(client, "set_text", {{"widget", "password_edit"}, {"text", "secret"}}));
        result.push_back(
            call_tool(client, "set_text", {{"widget", "read_only_edit"}, {"text", "x"}}));
        result.push_back(call_tool(client, "list_widgets"));
        result.push_back(call_tool(client, "wait_for_idle"));
        return result;
    });

    ASSERT_EQ(results.size(), 5U);
    EXPECT_FALSE(results[0].is_error) << results[0].text;
    EXPECT_EQ(results[1].text, "Text field 'password_edit' now contains '********'.");
    EXPECT_TRUE(results[2].is_error);
    EXPECT_EQ(results[3].text.find("secret"), std::string::npos);

    EXPECT_EQ(m_window.password_edit->text(), "secret");
    EXPECT_EQ(m_window.events, (std::vector<std::string>{"submitted hello"}));
}

TEST_F(mcp_ui_tools_test, wait_for_idle_waits_for_the_activity_to_end)
{
    /**
     * The activity changes without being announced here: the fallback check notices it.
     */
    m_window.activity = {true, 0};
    QTimer::singleShot(300, &m_window, [this]() { m_window.activity = {false, 0}; });

    const auto [elapsed, waited] = run_client([port = m_port]() {
        test_client client(port);
        QElapsedTimer timer;
        timer.start();
        auto result = call_tool(client, "wait_for_idle");
        return std::make_pair(timer.elapsed(), result);
    });

    EXPECT_FALSE(waited.is_error) << waited.text;
    EXPECT_TRUE(waited.as_json()["idle"].get<bool>());
    EXPECT_GE(elapsed, 250);

    /**
     * The activity is only changed on the main thread, between the clients.
     */
    m_window.activity = {false, 1};
    const auto timed_out = run_client([port = m_port]() {
        test_client client(port);
        return call_tool(client, "wait_for_idle", {{"timeout_ms", 100}});
    });

    m_window.activity = {false, 0};
    const auto idle_with_zero_timeout = run_client([port = m_port]() {
        test_client client(port);
        return call_tool(client, "wait_for_idle", {{"timeout_ms", 0}});
    });

    EXPECT_TRUE(timed_out.is_error);
    EXPECT_TRUE(starts_with(timed_out.text, "The application is still busy after"))
        << timed_out.text;
    EXPECT_FALSE(idle_with_zero_timeout.is_error) << idle_with_zero_timeout.text;
}

TEST_F(mcp_ui_tools_test, screenshots_are_pngs_of_the_requested_size)
{
    const auto [window, shrunk] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "screenshot");
        auto second = call_tool(client, "screenshot", {{"max_width", 200}});
        return std::make_pair(first, second);
    });

    /**
     * @return the width from the PNG header.
     */
    const auto png_width = [](const tool_result &result) -> int {
        for (const auto &item : result.content)
        {
            if (item.value("type", "") == "image" && item.value("mimeType", "") == "image/png")
            {
                const auto png = QByteArray::fromBase64(
                    QByteArray::fromStdString(item["data"].get<std::string>()));
                if (png.size() < 24 || !png.startsWith("\x89PNG"))
                {
                    return -1;
                }

                const auto *bytes = reinterpret_cast<const unsigned char *>(png.constData());
                return (bytes[16] << 24) | (bytes[17] << 16) | (bytes[18] << 8) | bytes[19];
            }
        }

        return -1;
    };

    ASSERT_FALSE(window.is_error) << window.text;
    EXPECT_EQ(png_width(window), m_window.width());
    ASSERT_FALSE(shrunk.is_error) << shrunk.text;
    EXPECT_EQ(png_width(shrunk), 200);
}

TEST_F(mcp_ui_tools_test, wait_for_idle_can_ignore_a_running_enumeration)
{
    m_window.activity = {true, 1};
    QTimer::singleShot(200, &m_window, [this]() { m_window.activity = {true, 0}; });

    const auto [waited, with_enumeration] = run_client([port = m_port]() {
        test_client client(port);
        auto first = call_tool(client, "wait_for_idle", {{"ignore_enumeration", true}});
        auto second = call_tool(client, "wait_for_idle", {{"timeout_ms", 100}});
        return std::make_pair(first, second);
    });

    /**
     * Done once the device operation ended, while the enumeration still runs and is reported.
     */
    ASSERT_FALSE(waited.is_error) << waited.text;
    EXPECT_TRUE(waited.as_json()["idle"].get<bool>());
    EXPECT_TRUE(waited.as_json()["state"]["activity"]["enumerating"].get<bool>());
    EXPECT_EQ(waited.as_json()["state"]["activity"]["device_operations"], 0);
    EXPECT_TRUE(with_enumeration.is_error);
}

TEST_F(mcp_ui_tools_test, wait_for_idle_reacts_to_announced_changes_right_away)
{
    const auto [idle_elapsed, idle] = run_client([port = m_port]() {
        test_client client(port);
        QElapsedTimer timer;
        timer.start();
        auto result = call_tool(client, "wait_for_idle");
        return std::make_pair(timer.elapsed(), result);
    });

    ASSERT_FALSE(idle.is_error) << idle.text;
    EXPECT_LT(idle_elapsed, 100);

    m_window.set_activity({false, 1});
    QTimer::singleShot(200, &m_window, [this]() { m_window.set_activity({false, 0}); });

    const auto [busy_elapsed, settled] = run_client([port = m_port]() {
        test_client client(port);
        QElapsedTimer timer;
        timer.start();
        auto result = call_tool(client, "wait_for_idle");
        return std::make_pair(timer.elapsed(), result);
    });

    /**
     * Well before the fallback check, which would only notice it after 500 ms.
     */
    ASSERT_FALSE(settled.is_error) << settled.text;
    EXPECT_GE(busy_elapsed, 150);
    EXPECT_LT(busy_elapsed, 400);
}

TEST_F(mcp_ui_tools_test, waits_stop_when_their_client_goes_away)
{
    m_window.set_activity({false, 1});

    run_client([port = m_port]() {
        test_client client(port);
        client.send(make_request(make_call(1, "wait_for_idle", {{"timeout_ms", 30000}}).dump()));

        /**
         * Gone before any answer.
         */
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    });

    EXPECT_NE(m_window.findChild<QObject *>("mcp_wait_for_idle"), nullptr);

    /**
     * The next check after the disconnect ends the wait.
     */
    run_client([]() { std::this_thread::sleep_for(std::chrono::milliseconds(800)); });
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    EXPECT_EQ(m_window.findChild<QObject *>("mcp_wait_for_idle"), nullptr);
}
