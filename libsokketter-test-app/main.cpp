#include <cstdio>
#include <cstdlib>
#include <thread>

#include "libsokketter.h"

auto main(int /*argc*/, char * /*argv*/[]) -> int
{
    printf("libsokketter version: %s.\n\n", sokketter::version().to_string().c_str());

    const auto &devices = sokketter::devices();
    printf("Found %zu device(s):\n", devices.size());

    const auto max_time_between_toggle_msec = 1000;

    for (const auto &device : devices)
    {
        printf("  - %s.\n", device->to_string().c_str());

        const auto info = device->info();
        for (size_t socket = 0; socket < info.settings.sockets.size(); socket++)
        {
            /**
             * @brief "NAME, status: on/off/unknown", read from the device.
             */
            auto status = [&device, &info, socket]() {
                const auto state = device->power_state(socket).is_on;
                return info.settings.sockets[socket].name +
                       ", status: " + (!state.has_value() ? "unknown" : (*state ? "on" : "off"));
            };

            (void)device->power(socket, false);

            std::this_thread::sleep_for(std::chrono::milliseconds(max_time_between_toggle_msec));

            printf("      %zu: %s.\n", socket + 1, status().c_str());

            (void)device->power(socket, true);

            std::this_thread::sleep_for(std::chrono::milliseconds(max_time_between_toggle_msec));

            printf("      %zu: %s.\n", socket + 1, status().c_str());
        }
    }

    return EXIT_SUCCESS;
}
