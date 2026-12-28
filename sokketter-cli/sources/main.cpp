#include "cli_parser.h"

#include "libsokketter.h"

#include <cstdlib>
#include <iostream>

namespace {
    /**
     * @brief redirects sokketter and kommpot log output to stderr, keeping stdout free for the
     * command's own output so scripted usage of the CLI can rely on it.
     */
    auto cli_logging_callback(const sokketter::callback_response_structure &response) -> void
    {
        std::cerr << response.message << std::endl;
    }
} // namespace

auto main(int argc, char *argv[]) -> int
{
    sokketter::settings_structure settings;
    settings.logging_callback = cli_logging_callback;
    sokketter::set_settings(settings);

    if (!sokketter::initialize())
    {
        std::cerr << "Failed to initialize sokketter." << std::endl;
        return EXIT_FAILURE;
    }

    int return_code = EXIT_FAILURE;
    try
    {
        return_code = cli_parser::parse_and_process(argc, argv);
    }
    catch (const std::exception &e)
    {
        std::cerr << "Unexpected error: " << e.what() << std::endl;
    }

    /**
     * @attention a session whose device list could not be saved, or whose devices.json could not
     * be read, fails: changes made by the command are not kept.
     */
    if (!sokketter::deinitialize())
    {
        std::cerr << "The device list could not be saved to '"
                  << (sokketter::storage_path() / "devices.json").string()
                  << "'; changes made by this command are not kept." << std::endl;
        return_code = EXIT_FAILURE;
    }

    return return_code;
}
