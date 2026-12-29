#include "device_registry.h"

#include <database_storage.h>
#include <devices/power_strip_models.h>
#include <logging.h>

#include <algorithm>
#include <string>
#include <type_traits>
#include <utility>

auto device_registry::open() -> bool
{
    const auto records = database_storage::load();

    strips previous;
    connections closed;
    const std::lock_guard<std::mutex> lock(m_mutex);

    /**
     * @attention strips of an earlier session are retired, as close() does, in case the registry
     * is opened again without being closed.
     */
    previous.swap(m_strips);
    for (const auto &strip : previous)
    {
        closed.push_back(strip->retire());
    }

    if (!records.has_value())
    {
        m_is_open = false;
        return false;
    }

    for (const auto &record : *records)
    {
        const auto *entry = power_strip_models::find(record.storage_key);
        if (entry == nullptr)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                "Skipping the stored device '{}' of the unknown type '{}'.", record.id,
                record.storage_key);
            continue;
        }

        auto strip = entry->create(entry->model, persist());
        strip->restore(record);
        m_strips.push_back(std::move(strip));
    }

    m_is_open = true;
    return true;
}

auto device_registry::close() -> bool
{
    const std::lock_guard<std::mutex> write_lock(m_write_mutex);

    bool was_open = false;

    /**
     * @attention nothing is saved here: every lasting change is saved when it is made, so a
     * session that only read the strips never rewrites devices.json.
     * @attention the strips are destroyed after both locks are released, so that closing their
     * connections never runs under the list's mutex.
     */
    strips released;
    connections closed;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);

        was_open = m_is_open;

        SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Releasing device database resources.");

        released.swap(m_strips);
        m_is_open = false;

        /**
         * @attention an application may still hold the strips: retired, they report FORGOTTEN
         * instead of saving into a registry that no longer lists them.
         */
        for (const auto &strip : released)
        {
            closed.push_back(strip->retire());
        }
    }

    return was_open;
}

auto device_registry::save() -> bool
{
    /**
     * @attention the list is copied under m_mutex, but written under m_write_mutex only, so that
     * lookups never wait for the file. Copying inside m_write_mutex keeps the writes in the order
     * of the copies, so the last write always holds the latest list.
     */
    const std::lock_guard<std::mutex> write_lock(m_write_mutex);

    std::optional<std::vector<stored_power_strip>> records;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        records = records_locked();
    }

    return records.has_value() && database_storage::save(*records);
}

auto device_registry::persist() -> persist_function
{
    return [this]() { return save(); };
}

auto device_registry::snapshot() const -> strips
{
    const std::lock_guard<std::mutex> lock(m_mutex);

    return m_strips;
}

auto device_registry::find(const std::string &id) const -> std::shared_ptr<power_strip_base>
{
    const std::lock_guard<std::mutex> lock(m_mutex);

    for (const auto &strip : m_strips)
    {
        if (strip->id() == id)
        {
            return strip;
        }
    }

    return nullptr;
}

auto device_registry::forget(const std::shared_ptr<sokketter::power_strip> &device) -> bool
{
    connections closed;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);

        const auto it = std::find_if(m_strips.begin(), m_strips.end(),
            [&device](const std::shared_ptr<power_strip_base> &strip) {
                return strip.get() == device.get();
            });
        if (it != m_strips.end())
        {
            closed.push_back((*it)->retire());
            m_strips.erase(it);
        }
    }

    return save();
}

auto device_registry::integrate(strips found, const sokketter::device_filter &searched,
    const std::set<std::string> &answered_ids, bool needs_save) -> strips
{
    strips result;

    /**
     * @attention declared before the lock, so that the dropped connections close after it is
     * released.
     */
    connections released;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);

        result = integrate_locked(std::move(found), searched, answered_ids, needs_save, released);
    }

    /**
     * @attention saved after the list's mutex is released: see save().
     */
    if (needs_save)
    {
        save();
    }

    return result;
}

auto device_registry::integrate_locked(strips found, const sokketter::device_filter &searched,
    const std::set<std::string> &answered_ids, bool &needs_save, connections &released) -> strips
{
    for (auto &device : found)
    {
        needs_save |= add_locked(std::move(device));
    }

    /**
     * @brief sorts the database by device name. Each name is read once, since a strip can be
     * renamed on another thread at any time: a name changing between two comparisons would break
     * the sort. The stable sort keeps strips of the same name in a fixed order. The pointers are
     * copied, not moved, so m_strips is unchanged if reading a name throws; the write-back below
     * cannot throw, and every strip it overwrites is still held by by_name or by an earlier entry
     * of m_strips, so no strip is destroyed under the lock.
     */
    std::vector<std::pair<std::string, std::shared_ptr<power_strip_base>>> by_name;
    by_name.reserve(m_strips.size());
    for (const auto &strip : m_strips)
    {
        by_name.emplace_back(strip->info().settings.name, strip);
    }

    std::stable_sort(by_name.begin(), by_name.end(),
        [](const auto &a, const auto &b) { return a.first < b.first; });

    for (std::size_t index = 0; index < by_name.size(); ++index)
    {
        m_strips[index] = std::move(by_name[index].second);
    }

    /**
     * @brief stored devices of the searched types that did not answer during this
     * enumeration run (e.g. unplugged or powered off manually) are detached so that they
     * stop reporting themselves as connected. Their identity and last known address are kept,
     * so the next run probes them there again and re-searches for them when they come back.
     */
    detach_locked(searched, answered_ids, released);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Created devices: {}.", m_strips.size());

    return m_strips;
}

auto device_registry::detach_missing(const sokketter::device_filter &searched,
    const std::set<std::string> &answered_ids) -> detach_result
{
    /**
     * @attention declared before the lock, so that the dropped connections close after it is
     * released.
     */
    connections released;

    const std::lock_guard<std::mutex> lock(m_mutex);

    detach_result result;
    result.has_detached = detach_locked(searched, answered_ids, released);
    result.devices = m_strips;

    return result;
}

auto device_registry::records_locked() const -> std::optional<std::vector<stored_power_strip>>
{
    if (!m_is_open)
    {
        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
            "The device database was never read, so it is not written either; changes of this "
            "session are not kept.");
        return std::nullopt;
    }

    std::vector<stored_power_strip> records;
    records.reserve(m_strips.size());
    for (const auto &strip : m_strips)
    {
        records.push_back(strip->record());
    }

    return records;
}

auto device_registry::add_locked(std::shared_ptr<power_strip_base> device) -> bool
{
    /**
     * @brief the identity is checked against the live list rather than against the snapshot the
     * search worked with, so that a device integrated in the meantime by another search is not
     * duplicated.
     */
    const auto id = device->id();
    const auto it = std::find_if(m_strips.begin(), m_strips.end(),
        [&id](const std::shared_ptr<power_strip_base> &item) { return item->id() == id; });
    if (it != m_strips.end())
    {
        return false;
    }

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "{}: new device was successfully added to database!",
        device->to_string());

    m_strips.push_back(std::move(device));
    return true;
}

auto device_registry::detach_locked(const sokketter::device_filter &searched,
    const std::set<std::string> &answered_ids, connections &released) -> bool
{
    bool has_detached = false;

    for (auto &device : m_strips)
    {
        if (!searched.includes(device->model().bus))
        {
            continue;
        }

        if (answered_ids.count(device->id()) != 0)
        {
            continue;
        }

        /**
         * @brief the device still reports itself as connected although it did not answer
         * during this enumeration run: it was disconnected manually (unplugged or powered off),
         * so detach it and keep its identity and last known address for the next run.
         */
        if (device->is_attached())
        {
            /**
             * @brief going offline after a manual disconnect is the normal outcome of an
             * enumeration, not an anomaly, so it is logged at debug level to keep the default
             * logs clean.
             */
            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: the device did not answer during the enumeration, detaching it; it stays "
                "in the database and will be probed and searched for again.",
                device->to_string());

            released.push_back(device->detach());
            has_detached = true;
        }
    }

    return has_detached;
}
