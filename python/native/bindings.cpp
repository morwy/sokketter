#include "def_blocking.h"
#include "log_queue.h"
#include "search_dispatch.h"

#include <libsokketter.h>

#include <pybind11/native_enum.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <pybind11/stl/filesystem.h>
#include <pybind11/stl_bind.h>

#include <chrono>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

/**
 * @attention the sockets of a power strip's settings are bound as a list type of their own, not
 * converted to a Python list: a converted list would be a copy, so that
 * settings.sockets[0].name = "x" would change nothing.
 */
PYBIND11_MAKE_OPAQUE(std::vector<sokketter::socket_configuration>)

namespace py = pybind11;

using sokketter_python::def_blocking;

namespace {
    /**
     * @brief quotes a string for a repr().
     * @param text the string.
     * @return the string as Python's repr() shows it.
     */
    auto quoted(const std::string &text) -> std::string
    {
        return py::repr(py::str(text)).cast<std::string>();
    }

    /**
     * @brief binds every enum of the public API as an enum.IntEnum.
     * @param module the module to add the enums to.
     */
    auto bind_enums(py::module_ &module) -> void
    {
        using sokketter::device_bus;
        using sokketter::enumeration_status;
        using sokketter::logging_level;
        using sokketter::operation_result;
        using sokketter::power_strip_authentication_type;

        py::native_enum<logging_level>(
            module, "LoggingLevel", "enum.IntEnum", "The severity of a library log message.")
            .value("TRACE", logging_level::TRACE)
            .value("DEBUG", logging_level::DEBUG)
            .value("INFO", logging_level::INFO)
            .value("WARN", logging_level::WARN)
            .value("ERR", logging_level::ERR)
            .value("CRIT", logging_level::CRIT)
            .value("OFF", logging_level::OFF)
            .finalize();

        py::native_enum<operation_result>(module, "OperationResult", "enum.IntEnum",
            "The outcome of an operation on a power strip.")
            .value("OK", operation_result::OK)
            .value("NOT_CONNECTED", operation_result::NOT_CONNECTED)
            .value("UNREACHABLE", operation_result::UNREACHABLE)
            .value("TRANSFER_FAILED", operation_result::TRANSFER_FAILED)
            .value("PASSWORD_MISSING", operation_result::PASSWORD_MISSING)
            .value("PASSWORD_REJECTED", operation_result::PASSWORD_REJECTED)
            .value("INVALID_SOCKET", operation_result::INVALID_SOCKET)
            .value("NOT_SUPPORTED", operation_result::NOT_SUPPORTED)
            .value("NOT_SAVED", operation_result::NOT_SAVED)
            .value("FORGOTTEN", operation_result::FORGOTTEN)
            .finalize();

        py::native_enum<device_bus>(
            module, "DeviceBus", "enum.IntEnum", "How a power strip is connected.")
            .value("TEST", device_bus::TEST)
            .value("USB", device_bus::USB)
            .value("ETHERNET", device_bus::ETHERNET)
            .finalize();

        py::native_enum<power_strip_authentication_type>(module, "AuthenticationType",
            "enum.IntEnum", "How a power strip authenticates its user.")
            .value("UNKNOWN", power_strip_authentication_type::UNKNOWN)
            .value("NONE", power_strip_authentication_type::NONE)
            .value("PASSWORD_ONLY", power_strip_authentication_type::PASSWORD_ONLY)
            .finalize();

        py::native_enum<enumeration_status>(
            module, "EnumerationStatus", "enum.IntEnum", "The progress of a device search.")
            .value("UNKNOWN", enumeration_status::UNKNOWN)
            .value("LOOKING_FOR_NEW_USB_DEVICES", enumeration_status::LOOKING_FOR_NEW_USB_DEVICES)
            .value("LOOKING_FOR_KNOWN_ETHERNET_DEVICES",
                enumeration_status::LOOKING_FOR_KNOWN_ETHERNET_DEVICES)
            .value("LOOKING_FOR_NEW_ETHERNET_DEVICES",
                enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES)
            .value("COMPLETED", enumeration_status::COMPLETED)
            .finalize();
    }

    /**
     * @brief binds the settings of a power strip and of its sockets.
     * @param module the module to add the classes to.
     */
    auto bind_settings(py::module_ &module) -> void
    {
        using sokketter::power_strip_settings;
        using sokketter::socket_configuration;

        py::class_<socket_configuration>(
            module, "SocketConfiguration", "The settings of one socket.")
            .def(py::init([](std::string name, std::string description,
                              uint32_t configurable_reset_msec) {
                return socket_configuration{
                    std::move(name), std::move(description), configurable_reset_msec};
            }),
                py::kw_only(), py::arg("name") = socket_configuration{}.name,
                py::arg("description") = "", py::arg("configurable_reset_msec") = 0)
            .def_readwrite("name", &socket_configuration::name)
            .def_readwrite("description", &socket_configuration::description)
            .def_readwrite(
                "configurable_reset_msec", &socket_configuration::configurable_reset_msec)
            .def("__repr__", [](const socket_configuration &socket) {
                return "SocketConfiguration(name=" + quoted(socket.name) +
                       ", description=" + quoted(socket.description) +
                       ", configurable_reset_msec=" +
                       std::to_string(socket.configurable_reset_msec) + ")";
            });

        py::bind_vector<std::vector<socket_configuration>>(module, "SocketConfigurationList",
            "The socket settings of a power strip, editable in place.");
        py::implicitly_convertible<py::list, std::vector<socket_configuration>>();
        py::implicitly_convertible<py::tuple, std::vector<socket_configuration>>();

        py::class_<power_strip_settings>(
            module, "PowerStripSettings", "The settings of a power strip and its sockets.")
            .def(py::init([](std::string name, std::string description,
                              std::vector<socket_configuration> sockets) {
                return power_strip_settings{
                    std::move(name), std::move(description), std::move(sockets)};
            }),
                py::kw_only(), py::arg("name") = power_strip_settings{}.name,
                py::arg("description") = "",
                py::arg("sockets") = std::vector<socket_configuration>{})
            .def_readwrite("name", &power_strip_settings::name)
            .def_readwrite("description", &power_strip_settings::description)
            .def_readwrite("sockets", &power_strip_settings::sockets)
            .def("__repr__", [](const power_strip_settings &settings) {
                return "PowerStripSettings(name=" + quoted(settings.name) +
                       ", description=" + quoted(settings.description) + ", sockets=<" +
                       std::to_string(settings.sockets.size()) + " sockets>)";
            });
    }

    /**
     * @brief binds the read-only snapshot of a power strip's state.
     * @param module the module to add the class to.
     */
    auto bind_power_strip_info(py::module_ &module) -> void
    {
        using sokketter::power_strip_info;

        py::class_<power_strip_info>(module, "PowerStripInfo",
            "A snapshot of a power strip's state; it does not change when the strip does.")
            .def_readonly("id", &power_strip_info::id)
            .def_readonly("address", &power_strip_info::address)
            .def_readonly("model", &power_strip_info::model)
            .def_readonly("bus", &power_strip_info::bus)
            .def_readonly("authentication", &power_strip_info::authentication)
            .def_readonly("has_valid_credentials", &power_strip_info::has_valid_credentials)
            .def_readonly("is_connected", &power_strip_info::is_connected)
            .def_readonly("settings", &power_strip_info::settings)
            .def("__repr__", [](const power_strip_info &info) {
                return "PowerStripInfo(id=" + quoted(info.id) + ", model=" + quoted(info.model) +
                       ", name=" + quoted(info.settings.name) +
                       ", is_connected=" + (info.is_connected ? "True" : "False") + ")";
            });
    }

    /**
     * @brief binds the version and update-check information.
     * @param module the module to add the classes to.
     */
    auto bind_version(py::module_ &module) -> void
    {
        using sokketter::update_check_status;
        using sokketter::version_information;

        py::class_<version_information>(module, "VersionInfo", "The version of libsokketter.")
            .def_property_readonly("major", &version_information::major)
            .def_property_readonly("minor", &version_information::minor)
            .def_property_readonly("micro", &version_information::micro)
            .def_property_readonly("nano", &version_information::nano)
            .def_property_readonly("git_hash", &version_information::git_hash)
            .def("__str__", &version_information::to_string)
            .def("__repr__", [](const version_information &version) {
                return "VersionInfo(" + quoted(version.to_string()) +
                       ", git_hash=" + quoted(version.git_hash()) + ")";
            });

        py::class_<update_check_status>(
            module, "UpdateCheckStatus", "The result of the last update check.")
            .def_readonly("checked_at", &update_check_status::checked_at)
            .def_readonly("new_version", &update_check_status::new_version)
            .def("__repr__", [](const update_check_status &status) {
                return "UpdateCheckStatus(checked_at=" + quoted(status.checked_at) +
                       ", new_version=" + quoted(status.new_version) + ")";
            });
    }

    /**
     * @brief binds the device filter.
     * @param module the module to add the class to.
     */
    auto bind_device_filter(py::module_ &module) -> void
    {
        using sokketter::device_filter;

        py::class_<device_filter>(module, "DeviceFilter",
            "States which kinds of power strips are searched for and listed.")
            .def(py::init([](bool usb, bool ethernet) { return device_filter{usb, ethernet}; }),
                py::kw_only(), py::arg("usb") = true, py::arg("ethernet") = true)
            .def_readwrite("usb", &device_filter::usb)
            .def_readwrite("ethernet", &device_filter::ethernet)
            .def("includes", &device_filter::includes, py::arg("bus"),
                "Whether strips on this bus are searched for and listed.")
            .def("__repr__", [](const device_filter &filter) {
                return std::string("DeviceFilter(usb=") + (filter.usb ? "True" : "False") +
                       ", ethernet=" + (filter.ethernet ? "True" : "False") + ")";
            });
    }

    /**
     * @brief binds the power strip class.
     *
     * info() and is_connected() never block (libsokketter.h), so they keep the GIL; every other
     * member may do device I/O or file access and is bound with def_blocking().
     *
     * @param module the module to add the class to.
     */
    auto bind_power_strip(py::module_ &module) -> void
    {
        using sokketter::power_strip;

        py::class_<power_strip, std::shared_ptr<power_strip>> strip(
            module, "PowerStrip", "One power strip; sockets are counted from 0.");

        strip.def("info", &power_strip::info);
        strip.def("is_connected", &power_strip::is_connected);

        def_blocking(strip, "to_string", &power_strip::to_string);
        def_blocking(strip, "apply", &power_strip::apply, py::arg("settings"));
        def_blocking(strip, "log_in", &power_strip::log_in, py::arg("password"));
        def_blocking(strip, "log_out", &power_strip::log_out);
        def_blocking(strip, "verify_login", &power_strip::verify_login);
        def_blocking(strip, "power", &power_strip::power, py::arg("socket"), py::arg("on"));
        def_blocking(strip, "toggle", &power_strip::toggle, py::arg("socket"));
        def_blocking(
            strip, "power_state",
            [](power_strip &self, size_t socket) {
                const auto reading = self.power_state(socket);
                return std::make_pair(reading.result, reading.is_on);
            },
            py::arg("socket"));
    }

    /**
     * @brief binds the library's free functions.
     * @param module the module to add the functions to.
     */
    auto bind_functions(py::module_ &module) -> void
    {
        def_blocking(module, "initialize", &sokketter::initialize);
        def_blocking(module, "deinitialize", &sokketter::deinitialize);
        def_blocking(module, "storage_path", &sokketter::storage_path);

        def_blocking(module, "devices", &sokketter::devices,
            py::arg("filter") = sokketter::device_filter{});
        def_blocking(module, "device", &sokketter::device, py::arg("serial_number"));
        def_blocking(module, "forget_device", &sokketter::forget_device, py::arg("device"));

        module.def("version", &sokketter::version);
        module.def("release_link", &sokketter::release_link);
        def_blocking(module, "check_for_update_async", &sokketter::check_for_update_async);
        def_blocking(module, "last_update_check_status", &sokketter::last_update_check_status);

        module.def("operation_result_to_string", &sokketter::operation_result_to_string,
            py::arg("result"));
        module.def("succeeded", &sokketter::succeeded, py::arg("result"));
        module.def("enumeration_status_to_string", &sokketter::enumeration_status_to_string,
            py::arg("status"));
        module.def("power_strip_authentication_type_to_string",
            &sokketter::power_strip_authentication_type_to_string, py::arg("type"));
    }

    /**
     * @brief binds the background device search, whose callbacks reach Python through one
     * dispatcher (see search_dispatch.h).
     * @param module the module to add the functions to.
     */
    auto bind_search(py::module_ &module) -> void
    {
        module.def("set_search_dispatcher", &sokketter_python::set_search_dispatcher,
            py::arg("dispatcher"));
        def_blocking(module, "start_device_search_with_token",
            &sokketter_python::start_device_search_with_token, py::arg("filter"),
            py::arg("token"));
        def_blocking(module, "close_search_dispatch", &sokketter_python::close_search_dispatch,
            py::arg("timeout_seconds"));
    }

    /**
     * @brief sets the library's logging.
     *
     * With forward set, the library's messages go into the process's log queue, from which
     * wait_log() takes them; no Python code runs on the library's threads, which may hold locks
     * while they log. Without it, the library logs to the console.
     *
     * @param level the lowest level logged.
     * @param pattern the spdlog pattern of console output.
     * @param forward whether the messages go to the queue instead of the console.
     */
    auto set_logging(sokketter::logging_level level, const std::string &pattern, bool forward)
        -> void
    {
        sokketter::settings_structure settings;
        settings.logging_level = level;
        settings.logging_pattern = pattern;

        if (forward)
        {
            settings.logging_callback = [](sokketter::callback_response_structure response) {
                try
                {
                    sokketter_python::log_entry entry;
                    entry.level = response.level;
                    entry.file = response.file != nullptr ? response.file : "";
                    entry.line = response.line;
                    entry.function = response.function != nullptr ? response.function : "";
                    entry.message = std::move(response.message);
                    sokketter_python::process_log_queue().push(std::move(entry));
                }
                catch (...)
                {
                    // A message that cannot be copied is lost; logging never fails the caller.
                }
            };
        }

        sokketter::set_settings(settings);
    }

    /**
     * @brief binds the logging settings and the log queue.
     * @param module the module to add the functions to.
     */
    auto bind_logging(py::module_ &module) -> void
    {
        using sokketter_python::log_entry;

        py::class_<log_entry>(module, "LogMessage", "One library log message.")
            .def_readonly("level", &log_entry::level)
            .def_readonly("file", &log_entry::file)
            .def_readonly("line", &log_entry::line)
            .def_readonly("function", &log_entry::function)
            .def_readonly("message", &log_entry::message)
            .def("__repr__", [](const log_entry &entry) {
                return "LogMessage(level=" +
                       py::repr(py::cast(entry.level)).cast<std::string>() +
                       ", message=" + quoted(entry.message) + ")";
            });

        py::register_exception<sokketter_python::log_queue_closed>(module, "Closed");

        def_blocking(module, "set_logging", &set_logging, py::arg("level"), py::arg("pattern"),
            py::arg("forward"));
        def_blocking(
            module, "wait_log",
            [](int timeout_ms) {
                return sokketter_python::process_log_queue().wait(
                    std::chrono::milliseconds(timeout_ms));
            },
            py::arg("timeout_ms"));
        def_blocking(module, "close_log", []() { sokketter_python::process_log_queue().close(); });
    }
} // namespace

PYBIND11_MODULE(_sokketter, module)
{
    module.doc() = "Native bindings of libsokketter; use the sokketter package instead.";

    bind_enums(module);
    bind_settings(module);
    bind_power_strip_info(module);
    bind_version(module);
    bind_device_filter(module);
    bind_power_strip(module);
    bind_functions(module);
    bind_search(module);
    bind_logging(module);
}
