#ifndef LIBSOKKETTER_TESTS_TEST_SUPPORT_H
#define LIBSOKKETTER_TESTS_TEST_SUPPORT_H

#pragma once

#include <gtest/gtest.h>
#include <json/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

/**
 * @brief helpers shared by the library tests.
 */
namespace test_support {
    /**
     * @brief sets an environment variable.
     * @param name the variable.
     * @param value its new value.
     */
    inline auto set_env(const char *name, const std::string &value) -> void
    {
#ifdef _WIN32
        _putenv_s(name, value.c_str());
#else
        setenv(name, value.c_str(), 1);
#endif
    }

    /**
     * @brief removes an environment variable.
     * @param name the variable.
     */
    inline auto unset_env(const char *name) -> void
    {
#ifdef _WIN32
        _putenv_s(name, "");
#else
        unsetenv(name);
#endif
    }

    /**
     * @brief gives every test its own storage folder, so that devices.json starts empty.
     */
    class storage_folder
    {
    public:
        /**
         * @brief creates a new, empty folder and points LIBSOKKETTER_TEST_STORAGE_PATH at it.
         */
        storage_folder()
        {
            static std::atomic_int counter = 0;
            m_path =
                std::filesystem::temp_directory_path() /
                ("libsokketter-tests-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                    "-" + std::to_string(counter++));
            std::filesystem::create_directories(m_path);
            set_env("LIBSOKKETTER_TEST_STORAGE_PATH", m_path.string());
        }

        /**
         * @brief removes the variable and the folder with everything in it.
         */
        ~storage_folder()
        {
            unset_env("LIBSOKKETTER_TEST_STORAGE_PATH");
            std::error_code error;
            std::filesystem::remove_all(m_path, error);
        }

        /**
         * @brief not copyable: the folder is removed once.
         */
        storage_folder(const storage_folder &) = delete;

        /**
         * @brief not copyable: the folder is removed once.
         */
        auto operator=(const storage_folder &) -> storage_folder & = delete;

        /**
         * @brief the folder.
         * @return the folder's path.
         */
        [[nodiscard]] auto path() const -> const std::filesystem::path &
        {
            return m_path;
        }

        /**
         * @brief the device list in the folder.
         * @return the path of devices.json.
         */
        [[nodiscard]] auto database_path() const -> std::filesystem::path
        {
            return m_path / "devices.json";
        }

        /**
         * @brief reads devices.json.
         * @return its content, or null JSON if the file does not exist.
         */
        [[nodiscard]] auto read_database() const -> nlohmann::json
        {
            std::ifstream file(database_path());
            if (!file.is_open())
            {
                return nlohmann::json();
            }
            nlohmann::json j;
            file >> j;
            return j;
        }

        /**
         * @brief replaces devices.json.
         * @param content the new content, which need not be valid JSON.
         */
        auto write_database(const std::string &content) const -> void
        {
            std::ofstream file(database_path(), std::ios::trunc);
            file << content;
        }

    private:
        /**
         * @brief the folder.
         */
        std::filesystem::path m_path;
    };

    /**
     * @brief a flag one thread raises and another waits for.
     */
    class signal
    {
    public:
        /**
         * @brief raises the flag and wakes every waiter.
         * @attention notifies under the lock: a waiter may destroy the signal as soon as it
         * returns from wait(), which it cannot do before this call released the lock.
         */
        auto raise() -> void
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_raised = true;
            m_cv.notify_all();
        }

        /**
         * @brief waits until the flag is raised.
         * @param timeout how long to wait at most.
         * @return true if the flag was raised in time.
         */
        auto wait(std::chrono::milliseconds timeout = std::chrono::seconds(10)) -> bool
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            return m_cv.wait_for(lock, timeout, [this]() { return m_raised; });
        }

        /**
         * @brief tells whether the flag is raised, without waiting.
         * @return true if the flag is raised.
         */
        auto is_raised() -> bool
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            return m_raised;
        }

    private:
        /**
         * @brief guards the flag.
         */
        std::mutex m_mutex;

        /**
         * @brief wakes the waiters.
         */
        std::condition_variable m_cv;

        /**
         * @brief true once raised.
         */
        bool m_raised = false;
    };
} // namespace test_support

#endif // LIBSOKKETTER_TESTS_TEST_SUPPORT_H
