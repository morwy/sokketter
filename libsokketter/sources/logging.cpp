#include "logging.h"

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <vector>

#ifdef _WIN32
#    include <spdlog/sinks/msvc_sink.h>
#endif

#if defined(__linux__) || defined(__APPLE__)
#    include <spdlog/sinks/syslog_sink.h>
#endif

namespace {
    /**
     * @brief the name the library's loggers and syslog entries carry.
     */
    constexpr auto LOGGER_NAME = "sokketter";

    /**
     * @brief the current logger, or the silent one while no session runs.
     */
    struct logger_holder
    {
        /**
         * @brief guards current.
         */
        std::mutex mutex;

        /**
         * @brief the session's logger, or nullptr while no session runs.
         */
        std::shared_ptr<spdlog::logger> current = nullptr;

        /**
         * @brief a logger that discards everything.
         */
        std::shared_ptr<spdlog::logger> silent = nullptr;
    };

    /**
     * @brief the one logger holder of the process.
     * @return the holder.
     */
    auto holder() -> logger_holder &
    {
        /**
         * @attention created on first use and never destroyed, so that it outlives every strip
         * and every thread that may still log during program exit.
         */
        static auto *instance = []() {
            auto *created = new logger_holder();
            created->silent = std::make_shared<spdlog::logger>(
                LOGGER_NAME, std::make_shared<spdlog::sinks::null_sink_mt>());
            created->silent->set_level(spdlog::level::off);
            return created;
        }();

        return *instance;
    }

    /**
     * @brief replaces the session's logger, then flushes the previous one.
     * @param logger the new logger, or nullptr to log nothing.
     */
    auto set_current_logger(std::shared_ptr<spdlog::logger> logger) -> void
    {
        std::shared_ptr<spdlog::logger> previous = nullptr;
        {
            const std::lock_guard<std::mutex> lock(holder().mutex);
            previous = std::move(holder().current);
            holder().current = std::move(logger);
        }

        if (previous != nullptr)
        {
            previous->flush();
        }
    }

    /**
     * @brief where the messages go.
     * @param settings the logging settings.
     * @return only the callback if one is set; otherwise the console, plus the debugger output
     * on Windows and syslog on Linux and macOS.
     */
    auto create_sinks(const sokketter::settings_structure &settings)
        -> std::vector<spdlog::sink_ptr>
    {
        std::vector<spdlog::sink_ptr> sinks;

        if (settings.logging_callback != nullptr)
        {
            /**
             * @brief the sink keeps its own copy of the callback, so that it never needs to ask
             * for the current settings.
             */
            sinks.push_back(std::make_shared<spdlog::sinks::callback_sink_mt>(
                [callback = settings.logging_callback](const spdlog::details::log_msg &msg) {
                    callback(sokketter::callback_response_structure{
                        sokketter::logging_level(msg.level), msg.source.filename, msg.source.line,
                        msg.source.funcname, std::string(msg.payload.data(), msg.payload.size())});
                }));
            return sinks;
        }

        sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());

#ifdef _WIN32
        sinks.push_back(std::make_shared<spdlog::sinks::msvc_sink_mt>());
#endif

#if defined(__linux__) || defined(__APPLE__)
        sinks.push_back(
            std::make_shared<spdlog::sinks::syslog_sink_mt>(LOGGER_NAME, 0, LOG_USER, false));
#endif

        return sinks;
    }

    /**
     * @brief kommpot dereferences its logger without checking it, so it always keeps one: with
     * our logging off it gets its highest real level and a callback that drops everything.
     */
    auto silence_kommpot() -> void
    {
        kommpot::settings_structure settings;
        settings.logging_level = kommpot::logging_level::CRIT;
        settings.logging_callback = [](const kommpot::callback_response_structure &) {};
        kommpot::set_settings(settings);
    }

    /**
     * @brief passes kommpot's messages to the library's logger.
     * @param level the lowest level kommpot reports.
     */
    auto forward_kommpot(const sokketter::logging_level &level) -> void
    {
        kommpot::settings_structure settings;
        settings.logging_level = kommpot::logging_level(level);
        settings.logging_callback = [](const kommpot::callback_response_structure &response) {
            library_logger()->log(
                spdlog::source_loc{response.file, response.line, response.function},
                spdlog::level::level_enum(response.level), response.message);
        };
        kommpot::set_settings(settings);
    }
} // namespace

auto library_logger() -> std::shared_ptr<spdlog::logger>
{
    const std::lock_guard<std::mutex> lock(holder().mutex);

    return holder().current != nullptr ? holder().current : holder().silent;
}

auto logging_session::configure(const sokketter::settings_structure &settings) -> void
{
    const std::lock_guard<std::mutex> lock(m_mutex);

    m_settings = settings;
    apply(m_settings);
}

auto logging_session::start() -> void
{
    const std::lock_guard<std::mutex> lock(m_mutex);

    apply(m_settings);
}

auto logging_session::stop() -> void
{
    const std::lock_guard<std::mutex> lock(m_mutex);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "The logging session is finished.");

    silence_kommpot();
    set_current_logger(nullptr);
}

auto logging_session::apply(const sokketter::settings_structure &settings) -> void
{
    if (settings.logging_level == sokketter::logging_level::OFF)
    {
        silence_kommpot();
        set_current_logger(nullptr);
        return;
    }

    const auto sinks = create_sinks(settings);
    auto logger = std::make_shared<spdlog::logger>(LOGGER_NAME, sinks.begin(), sinks.end());
    logger->set_level(spdlog::level::level_enum(settings.logging_level));
    logger->set_pattern(settings.logging_pattern);

    set_current_logger(std::move(logger));
    forward_kommpot(settings.logging_level);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "A new logging session is started.");
}
