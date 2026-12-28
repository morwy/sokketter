/**
 * @brief replace_file: the target holds either the old or the new content, never a mix;
 * overwrite_file: an in-place write never shows a reader an empty file.
 */
#include "test_support.h"

#include <file_replace.h>

#include <atomic>
#include <fstream>
#include <sstream>
#include <thread>

namespace {
    /**
     * @brief reads a whole file.
     * @param path the file.
     * @return its content, or an empty text if it cannot be read.
     */
    auto read_text(const std::filesystem::path &path) -> std::string
    {
        std::ifstream file(path);
        std::stringstream content;
        content << file.rdbuf();
        return content.str();
    }

    /**
     * @brief counts the temporary files replace_file() left behind.
     * @param folder the folder to look in.
     * @return the number of files whose name contains ".tmp.".
     */
    auto leftovers(const std::filesystem::path &folder) -> size_t
    {
        size_t count = 0;
        for (const auto &entry : std::filesystem::directory_iterator(folder))
        {
            if (entry.path().filename().string().find(".tmp.") != std::string::npos)
            {
                ++count;
            }
        }
        return count;
    }
} // namespace

TEST(file_replace_test, writes_a_new_file_and_replaces_an_old_one)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "sub" / "file.json";

    ASSERT_TRUE(replace_file(path, "first"));
    EXPECT_EQ(read_text(path), "first");

    ASSERT_TRUE(replace_file(path, "second"));
    EXPECT_EQ(read_text(path), "second");
    EXPECT_EQ(leftovers(path.parent_path()), 0u);
}

TEST(file_replace_test, a_failed_replace_leaves_no_temporary_file)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "taken";
    std::filesystem::create_directories(path / "inside");

    EXPECT_FALSE(replace_file(path, "content"));
    EXPECT_TRUE(std::filesystem::is_directory(path));
    EXPECT_EQ(leftovers(folder.path()), 0u);
}

TEST(file_replace_test, a_symbolic_link_stays_a_link)
{
    test_support::storage_folder folder;
    const auto target = folder.path() / "real.json";
    const auto link = folder.path() / "link.json";
    ASSERT_TRUE(replace_file(target, "old"));

    std::error_code error_code;
    std::filesystem::create_symlink(target, link, error_code);
    if (error_code)
    {
        GTEST_SKIP() << "symbolic links are not available here: " << error_code.message();
    }

    ASSERT_TRUE(replace_file(link, "new"));

    EXPECT_TRUE(std::filesystem::is_symlink(link));
    EXPECT_EQ(read_text(target), "new");
}

TEST(file_replace_test, a_folder_that_cannot_be_made_fails_cleanly)
{
    test_support::storage_folder folder;
    const auto blocker = folder.path() / "blocker";
    ASSERT_TRUE(replace_file(blocker, "a file where a folder should be"));

    EXPECT_FALSE(replace_file(blocker / "file.json", "content"));
    EXPECT_EQ(read_text(blocker), "a file where a folder should be");
    EXPECT_EQ(leftovers(folder.path()), 0u);
}

TEST(file_replace_test, a_target_held_open_keeps_its_content_or_gets_the_new_one)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "open.json";
    ASSERT_TRUE(replace_file(path, "old"));

    std::ifstream reader(path);
    ASSERT_TRUE(reader.is_open());
    const bool replaced = replace_file(path, "new");
    reader.close();

#ifdef _WIN32
    /**
     * @brief Windows refuses to rename over a file another handle keeps open without sharing
     * deletion; the old content stays whole.
     */
    EXPECT_FALSE(replaced);
    EXPECT_EQ(read_text(path), "old");
#else
    EXPECT_TRUE(replaced);
    EXPECT_EQ(read_text(path), "new");
#endif
    EXPECT_EQ(leftovers(folder.path()), 0u);
}

#ifndef _WIN32
TEST(file_replace_test, the_target_keeps_its_permissions)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "secret.json";
    ASSERT_TRUE(replace_file(path, "old"));

    namespace fs = std::filesystem;
    fs::permissions(
        path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);

    ASSERT_TRUE(replace_file(path, "new"));
    EXPECT_EQ(fs::status(path).permissions() & fs::perms::all,
        fs::perms::owner_read | fs::perms::owner_write);
}
#endif

TEST(file_replace_test, overwrite_in_place_never_leaves_an_empty_file)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "in-place.json";
    ASSERT_TRUE(replace_file(path, "a long first content"));

    /**
     * @brief a shorter content is padded with spaces instead of cutting the file; a longer one
     * ends up exact.
     */
    ASSERT_TRUE(overwrite_file(path, "short"));
    EXPECT_EQ(read_text(path),
        "short" + std::string(std::string("a long first content").size() - 5, ' '));

    ASSERT_TRUE(overwrite_file(path, "a content longer than before"));
    EXPECT_EQ(read_text(path), "a content longer than before");

    EXPECT_FALSE(overwrite_file(folder.path() / "missing.json", "content"));
    EXPECT_FALSE(std::filesystem::exists(folder.path() / "missing.json"));
}

TEST(file_replace_test, a_reader_never_sees_an_in_place_write_empty)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "in-place.json";
    const std::string first(256 * 1024, 'a');
    const std::string second(200 * 1024, 'b');
    ASSERT_TRUE(replace_file(path, first));

    std::atomic_bool done = false;
    std::atomic_bool saw_empty = false;
    std::thread reader([&]() {
        while (!done)
        {
            std::error_code error_code;
            const auto size = std::filesystem::file_size(path, error_code);
            if (!error_code && size == 0)
            {
                saw_empty = true;
            }
        }
    });

    bool all_written = true;
    for (int write = 0; write < 300 && all_written; ++write)
    {
        all_written = overwrite_file(path, write % 2 == 0 ? second : first);
    }

    done = true;
    reader.join();
    EXPECT_TRUE(all_written);
    EXPECT_FALSE(saw_empty);
}

TEST(file_replace_test, a_shorter_in_place_write_stays_valid_json)
{
    test_support::storage_folder folder;
    const auto path = folder.path() / "in-place.json";
    const std::string longer = R"([{"id": "aa:bb", "name": "a rather long name"}])";
    const std::string shorter = R"([{"id": "aa:bb", "name": "short"}])";
    ASSERT_TRUE(replace_file(path, longer));

    ASSERT_TRUE(overwrite_file(path, shorter));
    EXPECT_EQ(std::filesystem::file_size(path), longer.size());

    const auto parsed = nlohmann::json::parse(read_text(path), nullptr, false);
    ASSERT_FALSE(parsed.is_discarded());
    EXPECT_EQ(parsed[0]["name"], "short");
}
