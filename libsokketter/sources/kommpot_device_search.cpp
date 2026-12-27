#include "kommpot_device_search.h"

auto kommpot_device_search::start() -> bool
{
    return kommpot::initialize();
}

auto kommpot_device_search::stop() -> void
{
    kommpot::deinitialize();
}

auto kommpot_device_search::find(const std::vector<kommpot::device_identification> &identifications)
    -> communications
{
    return kommpot::devices(identifications);
}

auto kommpot_device_search::find_async(
    const std::vector<kommpot::device_identification> &identifications,
    kommpot::device_callback device_cb, kommpot::status_callback status_cb) -> void
{
    kommpot::devices(identifications, std::move(device_cb), std::move(status_cb));
}
