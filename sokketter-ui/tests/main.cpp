#include <app_logger.h>

#include <gtest/gtest.h>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/spdlog.h>

#include <QCoreApplication>

/**
 * @brief the MCP server runs on the Qt event loop and logs through APP_LOGGER, which looks the
 * application logger up by name; a silent logger under that name stands in for the real one.
 */
auto main(int argc, char **argv) -> int
{
    QCoreApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);

    spdlog::create<spdlog::sinks::null_sink_mt>(LOGGER_NAME);

    const int result = RUN_ALL_TESTS();

    spdlog::drop_all();
    return result;
}
