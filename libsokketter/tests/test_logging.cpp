/**
 * @brief the logging session: where messages go, and that logging off is safe.
 */
#include "test_support.h"

#include <logging.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <mutex>
#include <string>
#include <vector>

namespace {
    /**
     * @brief collects what reaches an application's logging callback.
     */
    struct received_messages
    {
        /**
         * @brief guards messages.
         */
        std::mutex mutex;

        /**
         * @brief every message received, in order.
         */
        std::vector<std::string> messages;

        /**
         * @brief a logging callback that records each message.
         * @return the callback; this object must outlive it.
         */
        auto callback() -> std::function<void(sokketter::callback_response_structure)>
        {
            return [this](const sokketter::callback_response_structure &response) {
                const std::lock_guard<std::mutex> lock(mutex);
                messages.push_back(response.message);
            };
        }

        /**
         * @brief the number of messages received.
         * @return the number.
         */
        auto count() -> size_t
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return messages.size();
        }
    };

    /**
     * @brief logging settings that send messages to a collector.
     * @param received the collector; must outlive the settings' callback.
     * @param level the lowest level to pass on.
     * @return the settings.
     */
    auto settings_for(received_messages &received, sokketter::logging_level level)
        -> sokketter::settings_structure
    {
        sokketter::settings_structure settings;
        settings.logging_level = level;
        settings.logging_callback = received.callback();
        return settings;
    }
} // namespace

TEST(logging_test, messages_reach_the_application_callback)
{
    received_messages received;
    logging_session session;
    session.configure(settings_for(received, sokketter::logging_level::INFO));

    SPDLOG_LOGGER_INFO(SOKKETTER_LOGGER, "hello {}", 1);
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "below the level");

    session.stop();

    const std::lock_guard<std::mutex> lock(received.mutex);
    EXPECT_EQ(received.messages, (std::vector<std::string>{"hello 1"}));
}

TEST(logging_test, a_new_configuration_replaces_the_callback)
{
    received_messages first;
    received_messages second;
    logging_session session;

    session.configure(settings_for(first, sokketter::logging_level::INFO));
    SPDLOG_LOGGER_INFO(SOKKETTER_LOGGER, "one");
    session.configure(settings_for(second, sokketter::logging_level::INFO));
    SPDLOG_LOGGER_INFO(SOKKETTER_LOGGER, "two");
    session.stop();

    EXPECT_EQ(first.count(), 1u);
    EXPECT_EQ(second.count(), 1u);
}

TEST(logging_test, logging_off_and_stopped_logging_are_safe)
{
    received_messages received;
    logging_session session;

    session.configure(settings_for(received, sokketter::logging_level::OFF));
    ASSERT_NE(library_logger(), nullptr);
    SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "while off");

    session.configure(settings_for(received, sokketter::logging_level::INFO));
    session.stop();
    ASSERT_NE(library_logger(), nullptr);
    SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "after stop");

    EXPECT_EQ(received.count(), 0u);
}

TEST(logging_test, start_uses_the_last_configuration)
{
    received_messages received;
    logging_session session;

    session.configure(settings_for(received, sokketter::logging_level::INFO));
    session.stop();
    session.start();
    SPDLOG_LOGGER_INFO(SOKKETTER_LOGGER, "again");
    session.stop();

    EXPECT_EQ(received.count(), 1u);
}

TEST(logging_test, logging_before_any_configuration_is_safe)
{
    logging_session session;

    ASSERT_NE(library_logger(), nullptr);
    SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "before any configuration");
}

/**
 * @brief kommpot dereferences its own logger without checking it; with logging off and after
 * stop() it must still have one (acceptance check A12).
 */
TEST(logging_test, kommpot_can_log_while_logging_is_off_and_after_stop)
{
    received_messages received;
    logging_session session;
    session.configure(settings_for(received, sokketter::logging_level::OFF));

    ASSERT_TRUE(kommpot::initialize());

    /**
     * @brief a made-up USB id: the search finds nothing, and kommpot logs that.
     */
    kommpot::usb_device_identification nobody;
    nobody.vendor_id = 0x1234;
    nobody.product_id = 0x5678;

    EXPECT_TRUE(kommpot::devices({nobody}).empty());

    session.stop();
    EXPECT_TRUE(kommpot::devices({nobody}).empty());

    kommpot::deinitialize();

    EXPECT_EQ(received.count(), 0u);
}
