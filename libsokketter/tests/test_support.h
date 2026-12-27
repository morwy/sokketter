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

namespace test_support {
    inline auto set_env(const char *name, const std::string &value) -> void
    {
#ifdef _WIN32
        _putenv_s(name, value.c_str());
#else
        setenv(name, value.c_str(), 1);
#endif
    }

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

        ~storage_folder()
        {
            unset_env("LIBSOKKETTER_TEST_STORAGE_PATH");
            std::error_code error;
            std::filesystem::remove_all(m_path, error);
        }

        storage_folder(const storage_folder &) = delete;
        auto operator=(const storage_folder &) -> storage_folder & = delete;

        [[nodiscard]] auto path() const -> const std::filesystem::path &
        {
            return m_path;
        }

        [[nodiscard]] auto database_path() const -> std::filesystem::path
        {
            return m_path / "devices.json";
        }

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

        auto write_database(const std::string &content) const -> void
        {
            std::ofstream file(database_path(), std::ios::trunc);
            file << content;
        }

    private:
        std::filesystem::path m_path;
    };

    /**
     * @brief a flag one thread raises and another waits for.
     */
    class signal
    {
    public:
        auto raise() -> void
        {
            {
                const std::lock_guard<std::mutex> lock(m_mutex);
                m_raised = true;
            }
            m_cv.notify_all();
        }

        auto wait(std::chrono::milliseconds timeout = std::chrono::seconds(10)) -> bool
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            return m_cv.wait_for(lock, timeout, [this]() { return m_raised; });
        }

        auto is_raised() -> bool
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            return m_raised;
        }

    private:
        std::mutex m_mutex;
        std::condition_variable m_cv;
        bool m_raised = false;
    };
} // namespace test_support

#endif // LIBSOKKETTER_TESTS_TEST_SUPPORT_H
