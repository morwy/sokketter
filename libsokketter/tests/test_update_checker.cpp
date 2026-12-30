/**
 * @brief the update check without GitHub: version comparison, what is cached and when.
 */
#include "test_support.h"

#include <update_check_storage.h>
#include <update_checker.h>

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <optional>

namespace {
    /**
     * @brief points the update cache at a fresh folder and lets checks run.
     */
    class update_checker_test : public ::testing::Test
    {
    protected:
        /**
         * @brief the test's own storage folder.
         */
        test_support::storage_folder storage;

        /**
         * @brief the value LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK had before the test, if any.
         */
        std::optional<std::string> m_skip_value;

        /**
         * @brief lets checks run and points the cache into the storage folder.
         */
        auto SetUp() -> void override
        {
            if (const char *value = std::getenv("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK"))
            {
                m_skip_value = value;
                test_support::unset_env("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK");
            }
            test_support::set_env("LIBSOKKETTER_TEST_UPDATE_CHECK_PATH",
                (storage.path() / "update-check.json").string());
        }

        /**
         * @brief restores the environment variables.
         */
        auto TearDown() -> void override
        {
            test_support::unset_env("LIBSOKKETTER_TEST_UPDATE_CHECK_PATH");
            test_support::unset_env("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK");
            if (m_skip_value.has_value())
            {
                test_support::set_env("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK", *m_skip_value);
            }
        }

        /**
         * @brief a fake GitHub answer.
         * @param tag the release tag to answer with, e.g. "v1.2.3".
         * @return a fetch function that answers with that tag.
         */
        static auto answer_with(const std::string &tag) -> update_checker::fetch_function
        {
            return [tag]() { return R"({"tag_name": ")" + tag + R"("})"; };
        }
    };
} // namespace

TEST(update_version_test, compares_versions_by_number)
{
    EXPECT_TRUE(is_newer_version("1.2.3", "1.2.4"));
    EXPECT_TRUE(is_newer_version("v1.9.0", "v1.10.0"));
    EXPECT_TRUE(is_newer_version("1.2", "1.2.0.1"));
    EXPECT_FALSE(is_newer_version("1.2.3", "1.2.3"));
    EXPECT_FALSE(is_newer_version("1.2.3.0", "v1.2.3"));
    EXPECT_FALSE(is_newer_version("2.0.0", "1.99.99"));
    EXPECT_FALSE(is_newer_version("1.0.0", "garbage"));
    EXPECT_TRUE(is_newer_version("garbage", "0.0.1"));
}

TEST_F(update_checker_test, a_newer_release_is_cached_and_reported)
{
    update_checker checker(answer_with("v250.0.0"));
    checker.check_async();
    checker.stop();

    const auto status = checker.last_status();
    EXPECT_EQ(status.new_version, "v250.0.0");
    EXPECT_FALSE(status.checked_at.empty());
    EXPECT_EQ(update_check_storage::load().latest_version, "v250.0.0");
}

TEST_F(update_checker_test, an_older_release_is_cached_but_not_reported)
{
    update_checker checker(answer_with("v0.0.1"));
    checker.check_async();
    checker.stop();

    const auto status = checker.last_status();
    EXPECT_EQ(status.new_version, "");
    EXPECT_FALSE(status.checked_at.empty());
}

TEST_F(update_checker_test, a_failed_request_keeps_the_previous_result)
{
    update_check_storage::cached_status previous;
    previous.status.checked_at = "2026-01-01 10:00:00";
    previous.status.new_version = "v250.0.0";
    previous.latest_version = "v250.0.0";
    ASSERT_TRUE(update_check_storage::save(previous));

    update_checker checker([]() { return std::string("not json"); });
    checker.check_async();
    checker.stop();

    EXPECT_EQ(checker.last_status().checked_at, "2026-01-01 10:00:00");
}

TEST_F(update_checker_test, the_test_switch_skips_the_request)
{
    std::atomic_int requests = 0;
    test_support::set_env("LIBSOKKETTER_TEST_SKIP_UPDATE_CHECK", "1");

    update_checker checker([&requests]() {
        ++requests;
        return std::string();
    });
    checker.check_async();
    checker.stop();

    EXPECT_EQ(requests, 0);
}

TEST_F(update_checker_test, a_request_without_an_answer_keeps_the_previous_result)
{
    update_check_storage::cached_status previous;
    previous.status.checked_at = "2026-01-01 10:00:00";
    previous.latest_version = "v1.0.0";
    ASSERT_TRUE(update_check_storage::save(previous));

    update_checker checker([]() { return std::string(); });
    checker.check_async();
    checker.stop();

    EXPECT_EQ(checker.last_status().checked_at, "2026-01-01 10:00:00");
    EXPECT_EQ(update_check_storage::load().latest_version, "v1.0.0");
}

TEST_F(update_checker_test, old_cache_formats_load)
{
    const auto write_cache = [this](const std::string &content) {
        std::ofstream file(storage.path() / "update-check.json");
        file << content;
    };

    /**
     * @brief a text timestamp, and no latest version, which then follows the new version.
     */
    write_cache(R"({"timestamp": "2025-05-05 10:00:00", "new_version": "v9.0.0"})");
    auto cached = update_check_storage::load();
    EXPECT_EQ(cached.status.checked_at, "2025-05-05 10:00:00");
    EXPECT_EQ(cached.status.new_version, "v9.0.0");
    EXPECT_EQ(cached.latest_version, "v9.0.0");

    /**
     * @brief seconds since 1970, shown in local time.
     */
    write_cache(R"({"timestamp": 1700000000})");
    cached = update_check_storage::load();
    EXPECT_FALSE(cached.status.checked_at.empty());
    EXPECT_EQ(cached.status.new_version, "");

    /**
     * @brief something that is not JSON starts empty.
     */
    write_cache("not json");
    cached = update_check_storage::load();
    EXPECT_EQ(cached.status.checked_at, "");
}
