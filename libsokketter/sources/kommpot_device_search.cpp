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
