#include "power_strip_models.h"

#include <devices/energenie_lan_strip.h>
#include <devices/energenie_usb_strip.h>
#include <logging.h>

#include <type_traits>

namespace {
    /**
     * @brief the USB vendor id every supported USB model reports.
     */
    constexpr uint16_t USB_VENDOR_ID = 0x04b4;

    /**
     * @brief creates a detached strip of a class; the create function of a table row.
     * @tparam strip the strip's class.
     * @param model the row the strip belongs to.
     * @param persist saves the device database the strip belongs to.
     * @return the new strip.
     */
    template<typename strip>
    auto create_strip(const power_strip_model &model, persist_function persist)
        -> std::shared_ptr<power_strip_base>
    {
        return std::make_shared<strip>(model, std::move(persist));
    }

    /**
     * @brief what to search for to find a USB model.
     * @param product_id the model's USB product id.
     * @return the identification, with the common vendor id.
     */
    auto usb_identification(uint16_t product_id) -> kommpot::usb_device_identification
    {
        kommpot::usb_device_identification identification;
        identification.vendor_id = USB_VENDOR_ID;
        identification.product_id = product_id;
        return identification;
    }

    /**
     * @brief what to search for to find a LAN strip.
     * @return any host answering on port 80 whose MAC address belongs to Energenie.
     */
    auto lan_identification() -> kommpot::http_device_identification
    {
        kommpot::http_device_identification identification;
        identification.address = "*";
        identification.port = 80;
        identification.mac = "88:B6:27:*";
        return identification;
    }

    /**
     * @brief makes the table row of a USB model; they all speak the same protocol.
     * @param storage_key the model's name in devices.json; must never change once released.
     * @param display_name the model's name shown to users.
     * @param socket_count the number of sockets.
     * @param product_id the model's USB product id.
     * @return the table row.
     */
    auto usb_model(const char *storage_key, const char *display_name, size_t socket_count,
        uint16_t product_id) -> supported_model
    {
        return supported_model{
            power_strip_model{storage_key, display_name, sokketter::device_bus::USB,
                sokketter::power_strip_authentication_type::NONE, socket_count},
            usb_identification(product_id), &create_strip<energenie_usb_strip>};
    }

    /**
     * @brief attaches a new strip to the connection it was found at.
     * @param strip the new strip.
     * @param communication the connection a search found.
     * @return the strip, or nullptr if it did not answer.
     */
    auto initialized(std::shared_ptr<power_strip_base> strip,
        const std::shared_ptr<kommpot::device_communication> &communication)
        -> std::shared_ptr<power_strip_base>
    {
        return strip->initialize(communication) ? strip : nullptr;
    }
} // namespace

auto power_strip_models::all() -> const std::vector<supported_model> &
{
    /**
     * @attention a new USB model with the same protocol is one more row here.
     */
    static const std::vector<supported_model> models = {
        usb_model("GEMBIRD-MSIS-PM", "Gembird MSIS-PM", 1, 0xfd10),
        usb_model("GEMBIRD-MSIS-PM2", "Gembird MSIS-PM (2)", 1, 0xfd12),
        usb_model("GEMBIRD-SIS-PM", "Gembird SIS-PM", 4, 0xfd11),
        usb_model("ENERGENIE-EG-PMS", "Energenie EG-PMS", 4, 0xfd13),
        usb_model("ENERGENIE-EG-PMS2", "Energenie EG-PMS2", 4, 0xfd15),
        supported_model{power_strip_model{"ENERGENIE-EG-PMXX-LAN", "Energenie EG-PMxx-LAN",
                            sokketter::device_bus::ETHERNET,
                            sokketter::power_strip_authentication_type::PASSWORD_ONLY, 4},
            lan_identification(), &create_strip<energenie_lan_strip>},
    };

    return models;
}

auto power_strip_models::search_identifications(const sokketter::device_filter &filter)
    -> std::vector<kommpot::device_identification>
{
    std::vector<kommpot::device_identification> identifications;

    for (const auto &entry : all())
    {
        if (filter.includes(entry.model.bus))
        {
            identifications.push_back(entry.identification);
        }
    }

    return identifications;
}

auto power_strip_models::last_address_probes(
    const std::vector<std::shared_ptr<power_strip_base>> &database,
    const sokketter::device_filter &filter) -> std::vector<last_address_probe>
{
    std::vector<last_address_probe> probes;

    for (const auto &device : database)
    {
        if (device == nullptr)
        {
            continue;
        }

        if (!filter.includes(device->model().bus))
        {
            continue;
        }

        const auto address = device->address();

        /**
         * @brief a targeted probe needs both the last known address and the MAC identity to
         * verify the answer against.
         */
        if (address.empty() || device->id().empty())
        {
            continue;
        }

        const auto *entry = find(device->model().storage_key);
        if (entry == nullptr || entry->model.bus != sokketter::device_bus::ETHERNET)
        {
            continue;
        }

        const auto *identification =
            std::get_if<kommpot::http_device_identification>(&entry->identification);
        if (identification == nullptr)
        {
            continue;
        }

        last_address_probe probe;
        probe.identification.address = address;
        probe.identification.port = identification->port;
        // MAC is probed as a wildcard; the caller compares the answered MAC against the
        // stored id, which is carried in probe.device.
        probe.identification.mac = "*";
        probe.device = device;

        probes.push_back(probe);
    }

    return probes;
}

auto power_strip_models::create(std::shared_ptr<kommpot::device_communication> communication,
    const persist_function &persist) -> std::shared_ptr<power_strip_base>
{
    const auto &identification_variant = communication->identification();

    if (const auto *identification =
            std::get_if<kommpot::usb_device_identification>(&identification_variant))
    {
        for (const auto &entry : all())
        {
            const auto *known =
                std::get_if<kommpot::usb_device_identification>(&entry.identification);
            if (known != nullptr && identification->vendor_id == known->vendor_id &&
                identification->product_id == known->product_id)
            {
                return initialized(entry.create(entry.model, persist), communication);
            }
        }

        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Provided USB communication is not supported: {}, VID{}:PID{}, at port {}!",
            identification->name, identification->vendor_id, identification->product_id,
            identification->port);
    }

    if (const auto *identification =
            std::get_if<kommpot::ethernet_device_identification>(&identification_variant))
    {
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Provided Ethernet communication is not supported: {}, at port {}!",
            identification->name, identification->port);
    }

    if (const auto *identification =
            std::get_if<kommpot::http_device_identification>(&identification_variant))
    {
        for (const auto &entry : all())
        {
            const auto *known =
                std::get_if<kommpot::http_device_identification>(&entry.identification);
            if (known != nullptr && identification->port == known->port)
            {
                return initialized(entry.create(entry.model, persist), communication);
            }
        }

        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "Provided HTTP communication is not supported: {}, at port {}!", identification->name,
            identification->port);
    }

    SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Provided communication is not supported!");

    return nullptr;
}

auto power_strip_models::find(const std::string &storage_key) -> const supported_model *
{
    for (const auto &entry : all())
    {
        if (entry.model.storage_key == storage_key)
        {
            return &entry;
        }
    }

    return nullptr;
}
