#ifndef DEVICE_REGISTRY_H
#define DEVICE_REGISTRY_H

#pragma once

#include <devices/power_strip_base.h>
#include <devices/power_strip_model.h>
#include <libsokketter.h>

#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

/**
 * @brief keeps the list of known strips consistent with devices.json.
 * @attention every function may be called from any thread. No device I/O is done and no callback
 * is called while the list's mutex is held; it is held while the file is written.
 */
class device_registry
{
public:
    using strips = std::vector<std::shared_ptr<power_strip_base>>;

    struct detach_result
    {
        bool has_detached = false;

        /**
         * @brief the whole list, copied under the same lock as the detaching.
         */
        strips devices;
    };

    /**
     * @brief loads devices.json.
     * @return false if the file exists but cannot be opened: the registry then stays closed.
     */
    auto open() -> bool;

    /**
     * @brief saves, then forgets all strips.
     */
    auto close() -> bool;

    /**
     * @brief writes devices.json.
     * @return false, writing nothing, while closed: a list that was never read must not replace
     * the file.
     */
    auto save() -> bool;

    /**
     * @brief what every strip of this registry calls to save.
     */
    [[nodiscard]] auto persist() -> persist_function;

    [[nodiscard]] auto snapshot() const -> strips;
    [[nodiscard]] auto find(const std::string &id) const -> std::shared_ptr<power_strip_base>;

    /**
     * @brief removes a strip and saves.
     */
    auto forget(const std::shared_ptr<sokketter::power_strip> &device) -> bool;

    /**
     * @brief adds the new strips, sorts the list by name, saves if needed, and detaches the
     * searched strips that did not answer.
     * @return the whole list.
     */
    auto integrate(strips found, const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids, bool needs_save) -> strips;

    /**
     * @brief detaches the strips of the searched types that did not answer.
     */
    auto detach_missing(const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids) -> detach_result;

private:
    mutable std::mutex m_mutex;
    strips m_strips;

    /**
     * @brief true once devices.json was read, or found missing.
     */
    bool m_is_open = false;

    auto save_locked() -> bool;
    auto add_locked(std::shared_ptr<power_strip_base> device) -> bool;
    auto detach_locked(const sokketter::device_filter &searched,
        const std::set<std::string> &answered_ids) -> bool;
};

#endif // DEVICE_REGISTRY_H
