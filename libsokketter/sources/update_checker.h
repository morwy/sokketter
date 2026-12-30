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
     * @brief asks GitHub for the latest release.
     *
     * Returns GitHub's answer, or an empty text on failure.
     */
    using fetch_function = std::function<std::string()>;

    /**
     * @brief the page of the latest release.
     */
    inline static constexpr auto RELEASE_LINK =
        "https://github.com/morwy/sokketter/releases/latest";

    /**
     * @brief creates a checker.
     * @param fetch asks GitHub for the latest release; tests pass a fake.
     */
    explicit update_checker(fetch_function fetch);

    /**
     * @brief waits for a running check to end.
     */
    ~update_checker();

    /**
     * @brief not copyable: the checker owns its thread.
     */
    update_checker(const update_checker &) = delete;

    /**
     * @brief not copyable: the checker owns its thread.
     */
    auto operator=(const update_checker &) -> update_checker & = delete;

    /**
     * @brief starts a check in the background, unless one is running already.
     *
     * The result is written to the cache.
     */
    auto check_async() -> void;

    /**
     * @brief reads the cached result of the latest check.
     * @return the cached result, judged against this library's version: new_version is empty
     * unless the cached release is newer than this library.
     */
    [[nodiscard]] auto last_status() const -> sokketter::update_check_status;

    /**
     * @brief waits for a running check to end.
     */
    auto stop() -> void;

private:
    /**
     * @brief asks GitHub for the latest release.
     */
    fetch_function m_fetch;

    /**
     * @brief serializes reading and writing the cache.
     */
    mutable std::mutex m_cache_mutex;

    /**
     * @brief guards m_thread.
     */
    std::mutex m_thread_mutex;

    /**
     * @brief the thread of the latest check.
     */
    std::thread m_thread;

    /**
     * @brief true while a check runs.
     */
    std::atomic_bool m_running = false;

    /**
     * @brief asks GitHub for the latest release and caches the answer; runs on m_thread.
     */
    auto run_check() -> void;
};

/**
 * @brief compares two versions.
 *
 * A leading "v" and any characters other than digits and dots are ignored.
 *
 * @param current_version the running version.
 * @param candidate_version the version to compare it with.
 * @return true if candidate_version is newer than current_version.
 */
auto is_newer_version(const std::string &current_version, const std::string &candidate_version)
    -> bool;

/**
 * @brief the real request to GitHub for the latest release.
 * @return GitHub's answer, or an empty text on failure.
 */
auto fetch_latest_release() -> std::string;

#endif // UPDATE_CHECKER_H
