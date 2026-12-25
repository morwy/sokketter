#include <linux_theme_change_detection.h>

#ifdef Q_OS_LINUX

#    include <gtest/gtest.h>

TEST(linux_theme_change_detection_test, explicit_appearance_preference_wins)
{
    EXPECT_EQ(linux_theme_prefers_dark(1U, QStringLiteral("Yaru")), true);
    EXPECT_EQ(linux_theme_prefers_dark(2U, QStringLiteral("Yaru-dark")), false);
    EXPECT_EQ(linux_theme_prefers_dark(1U, std::nullopt), true);
    EXPECT_EQ(linux_theme_prefers_dark(2U, std::nullopt), false);
}

TEST(linux_theme_change_detection_test, gtk_theme_name_decides_without_preference)
{
    EXPECT_EQ(linux_theme_prefers_dark(0U, QStringLiteral("Yaru-dark")), true);
    EXPECT_EQ(linux_theme_prefers_dark(0U, QStringLiteral("Adwaita-Dark")), true);
    EXPECT_EQ(linux_theme_prefers_dark(std::nullopt, QStringLiteral("Adwaita:dark")), true);
    EXPECT_EQ(linux_theme_prefers_dark(0U, QStringLiteral("Yaru")), false);
    EXPECT_EQ(linux_theme_prefers_dark(std::nullopt, QStringLiteral("Yaru-darkblue")), false);
}

TEST(linux_theme_change_detection_test, no_information_means_no_preference)
{
    EXPECT_EQ(linux_theme_prefers_dark(std::nullopt, std::nullopt), std::nullopt);
    EXPECT_EQ(linux_theme_prefers_dark(0U, std::nullopt), std::nullopt);
    EXPECT_EQ(linux_theme_prefers_dark(0U, QString()), std::nullopt);
    EXPECT_EQ(linux_theme_prefers_dark(3U, std::nullopt), std::nullopt);
}

#endif
