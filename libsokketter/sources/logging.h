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
 * @return never null: a silent logger stands in while no logging session is running.
 * @attention does not use spdlog's registry, which may already be destroyed when strips are
 * destroyed at program exit.
 */
[[nodiscard]] auto library_logger() -> std::shared_ptr<spdlog::logger>;

#define SOKKETTER_LOGGER library_logger()

/**
 * @brief routes the library's and kommpot's log messages to the application.
 */
class logging_session
{
public:
    /**
     * @brief stores the settings and applies them at once.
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
    std::mutex m_mutex;
    sokketter::settings_structure m_settings;

    auto apply(const sokketter::settings_structure &settings) -> void;
};

#endif // LOGGING_H
