#ifndef DEVICE_REGISTRY_H
#define DEVICE_REGISTRY_H

#pragma once

#include <devices/power_strip_base.h>
#include <devices/power_strip_model.h>
#include <libsokketter.h>

#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

/**
 * @brief keeps the list of known strips consistent with devices.json.
 * @attention every function may be called from any thread. No device I/O is done, no callback is
 * called, no connection is closed and no file is written while the list's mutex is held.
 */
class device_registry
{
public:
    /**
     * @brief a list of strips, as the registry hands it out: a copy of the pointers.
     */
    using strips = std::vector<std::shared_ptr<power_strip_base>>;

    /**
     * @brief the outcome of detach_missing().
     */
    struct detach_result
    {
        /**
         * @brief true if at least one strip was detached.
         */
        bool has_detached = false;

        /**
         * @brief the whole list, copied under the same lock as the detaching.
         */
        strips devices;
    };

    /**
     * @brief loads devices.json.
     * @return true if the file was read, or does not exist yet; false if the file exists but cannot
     * be opened: the registry then stays closed.
     */
    auto open() -> bool;

    /**
     * @brief forgets all strips, without saving.
     *
     * Every lasting change was saved when it was made. The registry is closed afterwards: it
     * saves nothing until it is opened again.
     *
     * @return true if the registry was open; false if devices.json could not be read in this
     * session, so that no change of the session was kept.
     */
    auto close() -> bool;

    /**
     * @brief writes devices.json.
     * @return true if the file now holds the list; false, writing nothing, while closed: a list
     * that was never read must not replace the file.
     */
    auto save() -> bool;

    /**
     * @brief what every strip of this registry calls to save.
     * @return a function that saves this registry.
     * @attention the function refers to this registry, which must outlive every strip holding
     * it.
     */
    [[nodiscard]] auto persist() -> persist_function;

    /**
     * @brief copies the list.
     * @return the known strips, in the registry's order; the copy stays valid whatever happens to
     * the registry afterwards.
     */
    [[nodiscard]] auto snapshot() const -> strips;

    /**
     * @brief finds a strip by its identity.
     * @param id the serial number of a USB strip, or the MAC address of a LAN strip.
     * @return the strip, or nullptr if no known strip has that identity.
     */
    [[nodiscard]] auto find(const std::string &id) const -> std::shared_ptr<power_strip_base>;

    /**
     * @brief removes a strip and saves.
     * @param device the strip to remove; a strip the registry does not hold changes nothing.
     * @return true if the list was saved; the strip is removed either way.
     */
    auto forget(const std::shared_ptr<sokketter::power_strip> &device) -> bool;

    /**
     * @brief adds the new strips, sorts the list by name, saves if needed, and detaches the
     * searched strips that did not answer.
     * @param found strips created by the search; one whose identity is already known is
     * dropped.
     * @param searched the buses the search covered.
     * @param answered_ids the identities of the known strips that answered during the search.
     * @param needs_save true if a known strip changed during the search, e.g. adopted a new
     * address, so that the list must be saved even if nothing was added.
     * @return the whole list.
     */
    auto integrate(strips found, const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids, bool needs_save) -> strips;

    /**
     * @brief detaches the strips of the searched types that did not answer.
     * @param searched the buses the search covered; strips on other buses are left alone.
     * @param answered_ids the identities of the strips that answered during the search.
     * @return whether a strip was detached, and the whole list, copied under the same lock.
     */
    auto detach_missing(const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids) -> detach_result;

private:
    /**
     * @brief connections dropped under m_mutex, to be closed after it is released.
     */
    using connections = std::vector<std::shared_ptr<kommpot::device_communication>>;

    /**
     * @brief serializes the writes of devices.json, so that they happen in the order the list was
     * copied.
     * @attention lock order: taken before m_mutex.
     */
    std::mutex m_write_mutex;

    /**
     * @brief guards the list and the open state; never held while the file is written.
     */
    mutable std::mutex m_mutex;

    /**
     * @brief the known strips, sorted by name after every search.
     */
    strips m_strips;

    /**
     * @brief true once devices.json was read, or found missing.
     */
    bool m_is_open = false;

    /**
     * @brief copies the list as devices.json stores it.
     * @return the entries, or nullopt while closed: a list that was never read must not replace
     * the file.
     * @attention the caller holds m_mutex.
     */
    [[nodiscard]] auto records_locked() const -> std::optional<std::vector<stored_power_strip>>;

    /**
     * @brief adds the new strips, sorts the list by name, and detaches the searched strips that
     * did not answer.
     * @param found strips created by the search; one whose identity is already known is
     * dropped.
     * @param searched the buses the search covered.
     * @param answered_ids the identities of the known strips that answered during the search.
     * @param needs_save set to true if a strip was added.
     * @param released receives the connections of the detached strips.
     * @return the whole list.
     * @attention the caller holds m_mutex.
     */
    auto integrate_locked(strips found, const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids, bool &needs_save, connections &released)
        -> strips;

    /**
     * @brief adds a strip unless one with the same identity is already known.
     *
     * The identity is checked against the live list rather than against the snapshot a search
     * worked with, so that a strip added in the meantime by another search is not duplicated.
     *
     * @param device the strip to add.
     * @return true if the strip was added.
     * @attention the caller holds m_mutex.
     */
    auto add_locked(std::shared_ptr<power_strip_base> device) -> bool;

    /**
     * @brief detaches the strips of the searched types that did not answer.
     *
     * Their identity and last known address are kept, so that the next search probes them there
     * again.
     *
     * @param searched the buses the search covered.
     * @param answered_ids the identities of the strips that answered during the search.
     * @param released receives the connections of the detached strips, to be closed after
     * m_mutex is released.
     * @return true if a strip was detached.
     * @attention the caller holds m_mutex.
     */
    auto detach_locked(const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids, connections &released) -> bool;
};

#endif // DEVICE_REGISTRY_H
