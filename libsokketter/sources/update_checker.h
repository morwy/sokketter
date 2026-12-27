#ifndef UPDATE_CHECKER_H
#define UPDATE_CHECKER_H

#pragma once

#include <libsokketter.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

/**
 * @brief finds out whether a newer release exists.
 */
class update_checker
{
public:
    /**
     * @brief returns GitHub's answer for the latest release, or an empty text on failure.
     */
    using fetch_function = std::function<std::string()>;

    inline static constexpr auto RELEASE_LINK =
        "https://github.com/morwy/sokketter/releases/latest";

    explicit update_checker(fetch_function fetch);
    ~update_checker();

    update_checker(const update_checker &) = delete;
    auto operator=(const update_checker &) -> update_checker & = delete;

    /**
     * @brief starts a check in the background, unless one is running already.
     */
    auto check_async() -> void;

    /**
     * @brief the cached result of the latest check, judged against this library's version.
     */
    [[nodiscard]] auto last_status() const -> sokketter::update_check_status;

    /**
     * @brief waits for a running check to end.
     */
    auto stop() -> void;

private:
    fetch_function m_fetch;

    mutable std::mutex m_cache_mutex;
    std::mutex m_thread_mutex;
    std::thread m_thread;
    std::atomic_bool m_running = false;

    auto run_check() -> void;
};

/**
 * @brief true if candidate_version is newer than current_version; a leading "v" and any
 * characters other than digits and dots are ignored.
 */
auto is_newer_version(const std::string &current_version, const std::string &candidate_version)
    -> bool;

/**
 * @brief the real request to GitHub for the latest release.
 */
auto fetch_latest_release() -> std::string;

#endif // UPDATE_CHECKER_H
