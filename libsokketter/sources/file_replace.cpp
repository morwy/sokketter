#include "file_replace.h"

#include <logging.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <thread>

#ifdef _WIN32
#    include <windows.h>
#else
#    include <sys/stat.h>
#    include <unistd.h>
#endif

namespace {
    /**
     * @brief how often a rename is tried on Windows while another process (an antivirus scanner,
     * a second instance reading the file) holds the target open.
     */
    constexpr int RENAME_ATTEMPTS = 20;

    /**
     * @brief how long to wait between two rename attempts on Windows.
     */
    constexpr std::chrono::milliseconds RENAME_RETRY_DELAY{50};

    /**
     * @brief the temporary file a replacement is written to first.
     *
     * The name holds the process and thread, so that two writers never share one.
     *
     * @param destination the file to replace.
     * @return a path in the same folder, so that the rename never crosses file systems.
     */
    auto temporary_path_for(const std::filesystem::path &destination) -> std::filesystem::path
    {
        return destination.parent_path() /
               (destination.filename().string() + ".tmp." +
                   std::to_string(
#ifdef _WIN32
                       static_cast<unsigned long>(GetCurrentProcessId())
#else
                       static_cast<unsigned long>(getpid())
#endif
                           ) +
                   "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())));
    }

    /**
     * @brief the file a symbolic link points to, so that the link itself stays in place.
     * @param path the file to replace.
     * @return the link's target, or path itself if it is no link or the link cannot be read.
     */
    auto resolve_link(const std::filesystem::path &path) -> std::filesystem::path
    {
        std::error_code error_code;
        if (!std::filesystem::is_symlink(path, error_code))
        {
            return path;
        }

        auto target = std::filesystem::read_symlink(path, error_code);
        if (error_code)
        {
            return path;
        }

        return target.is_absolute() ? target : path.parent_path() / target;
    }

    /**
     * @brief true if the file exists and belongs to another user, e.g. a file of the normal user
     * while running with sudo: replacing it would take it away from its owner.
     * @param path the file to check.
     * @return true if it belongs to another user; always false on Windows.
     */
    auto belongs_to_another_user(const std::filesystem::path &path) -> bool
    {
#ifdef _WIN32
        (void)path;
        return false;
#else
        struct stat status = {};
        if (::stat(path.c_str(), &status) != 0)
        {
            return false;
        }

        return status.st_uid != ::geteuid();
#endif
    }

    /**
     * @brief writes the whole content and checks that it reached the file.
     * @param path the file to write; it is created or truncated.
     * @param content the content.
     * @return true if the whole content was written.
     */
    auto write_file(const std::filesystem::path &path, const std::string &content) -> bool
    {
        std::ofstream file(path.string(), std::ios::trunc);
        if (!file.is_open())
        {
            SPDLOG_LOGGER_ERROR(
                SOKKETTER_LOGGER, "Failed opening '{}' for writing!", path.string());
            return false;
        }

        file << content;
        file.flush();
        file.close();

        if (file.fail())
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed writing '{}'!", path.string());
            return false;
        }

        return true;
    }

    /**
     * @brief renames a file over another one.
     *
     * On Windows a target that another program holds open is retried for a while.
     *
     * @param source the file to rename.
     * @param target the file to replace.
     * @return no error if the target now is the source.
     */
    auto rename_over(const std::filesystem::path &source, const std::filesystem::path &target)
        -> std::error_code
    {
        std::error_code error_code;

#ifdef _WIN32
        for (int attempt = 0; attempt < RENAME_ATTEMPTS; ++attempt)
        {
            if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                return {};
            }

            const auto error = GetLastError();
            error_code = std::error_code(static_cast<int>(error), std::system_category());
            if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)
            {
                break;
            }

            std::this_thread::sleep_for(RENAME_RETRY_DELAY);
        }
#else
        std::filesystem::rename(source, target, error_code);
#endif

        return error_code;
    }
} // namespace

auto overwrite_file(const std::filesystem::path &path, const std::string &content) -> bool
{
    std::fstream file(path.string(), std::ios::in | std::ios::out | std::ios::binary);
    if (!file.is_open())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed opening '{}' for writing!", path.string());
        return false;
    }

    /**
     * @attention the file is never cut: a shorter content is padded with spaces up to the old
     * length, so the file is valid content plus whitespace at every moment after the write, and
     * nothing reopens the path, where the owner may have renamed a new file meanwhile.
     */
    file.seekg(0, std::ios::end);
    const auto old_size = static_cast<std::streamoff>(file.tellg());
    const auto new_size = static_cast<std::streamoff>(content.size());

    file.seekp(0);
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (old_size > new_size)
    {
        const std::string padding(static_cast<size_t>(old_size - new_size), ' ');
        file.write(padding.data(), static_cast<std::streamsize>(padding.size()));
    }

    file.flush();
    file.close();

    if (file.fail())
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed writing '{}'!", path.string());
        return false;
    }

    return true;
}

auto replace_file(const std::filesystem::path &path, const std::string &content) -> bool
{
    const auto destination = resolve_link(path);

    std::error_code error_code;
    std::filesystem::create_directories(destination.parent_path(), error_code);

    if (belongs_to_another_user(destination))
    {
        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
            "'{}' belongs to another user, so it is written in place to keep its owner.",
            destination.string());
        return overwrite_file(destination, content);
    }

    const auto temporary_path = temporary_path_for(destination);

    const auto remove_temporary = [&temporary_path]() {
        std::error_code ignored;
        std::filesystem::remove(temporary_path, ignored);
    };

    /**
     * @attention the temporary file gets the target's permissions before any content is written,
     * so that a password never sits in a file more readable than the one it replaces.
     */
    {
        std::ofstream create(temporary_path.string(), std::ios::trunc);
        if (!create.is_open())
        {
            SPDLOG_LOGGER_ERROR(
                SOKKETTER_LOGGER, "Failed opening '{}' for writing!", temporary_path.string());
            return false;
        }
    }

    const auto target_status = std::filesystem::status(destination, error_code);
    if (!error_code && std::filesystem::exists(target_status))
    {
        std::filesystem::permissions(temporary_path, target_status.permissions(),
            std::filesystem::perm_options::replace, error_code);
        if (error_code)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed copying the permissions of '{}': {}.",
                destination.string(), error_code.message());
            remove_temporary();
            return false;
        }
    }

    if (!write_file(temporary_path, content))
    {
        remove_temporary();
        return false;
    }

    error_code = rename_over(temporary_path, destination);
    if (error_code)
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed replacing '{}' with '{}': {}.",
            destination.string(), temporary_path.string(), error_code.message());
        remove_temporary();
        return false;
    }

    return true;
}
