#include <app_logger.h>

#include <gtest/gtest.h>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/spdlog.h>

#include <QApplication>

/**
 * @brief the MCP server runs on the Qt event loop and logs through APP_LOGGER, which looks the
 * application logger up by name; a silent logger under that name stands in for the real one.
 *
 * The UI tools need widgets, which run on the offscreen platform unless another one is asked for:
 * the tests need no display and never show a window on the desktop.
 */
auto main(int argc, char **argv) -> int
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    QApplication application(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);

    spdlog::create<spdlog::sinks::null_sink_mt>(LOGGER_NAME);

    const int result = RUN_ALL_TESTS();

    spdlog::drop_all();
    return result;
}
