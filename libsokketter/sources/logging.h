#ifndef LOGGING_H
#define LOGGING_H

#pragma once

#include <libsokketter.h>

#include <spdlog/logger.h>
#include <spdlog/spdlog.h>

#include <memory>
#include <mutex>

/**
 * @brief the logger all of the library's messages go to.
 * @return the session's logger; never null: a silent logger stands in while no logging session is
 * running.
 * @attention does not use spdlog's registry, which may already be destroyed when strips are
 * destroyed at program exit.
 */
[[nodiscard]] auto library_logger() -> std::shared_ptr<spdlog::logger>;

/**
 * @brief the logger to pass to the SPDLOG_LOGGER_* macros in the library.
 */
#define SOKKETTER_LOGGER library_logger()

/**
 * @brief routes the library's and kommpot's log messages to the application.
 */
class logging_session
{
public:
    /**
     * @brief stores the settings and applies them at once.
     * @param settings the new settings; they also apply to later sessions.
     * @attention level OFF stops our logger; kommpot keeps a logger that discards everything,
     * because kommpot cannot run without one.
     */
    auto configure(const sokketter::settings_structure &settings) -> void;

    /**
     * @brief starts logging with the settings configured last.
     */
    auto start() -> void;

    /**
     * @brief stops logging; later messages are discarded.
     */
    auto stop() -> void;

private:
    /**
     * @brief guards the settings and the loggers.
     */
    std::mutex m_mutex;

    /**
     * @brief the settings configured last.
     */
    sokketter::settings_structure m_settings;

    /**
     * @brief sets up the library's and kommpot's loggers for the given settings.
     * @param settings the settings to apply.
     * @attention the caller holds m_mutex.
     */
    auto apply(const sokketter::settings_structure &settings) -> void;
};

#endif // LOGGING_H
