#ifndef POWER_STRIP_MODELS_H
#define POWER_STRIP_MODELS_H

#pragma once

#include <devices/power_strip_model.h>
#include <libsokketter.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <memory>
#include <vector>

class power_strip_base;

/**
 * @brief one supported model: what it is, how to find it, and how to create it.
 */
struct supported_model
{
    power_strip_model model;

    /**
     * @brief what to search for, and what a found connection must match.
     */
    kommpot::device_identification identification;

    std::shared_ptr<power_strip_base> (*create)(
        const power_strip_model &model, persist_function persist);
};

/**
 * @brief lists the supported models.
 */
namespace power_strip_models {
    /**
     * @brief the table, in the order searches use it.
     */
    auto all() -> const std::vector<supported_model> &;

    /**
     * @brief what to search for to find the models the filter allows.
     */
    auto search_identifications(const sokketter::device_filter &filter)
        -> std::vector<kommpot::device_identification>;

    /**
     * @brief a look at the last known address of a stored network strip.
     */
    struct last_address_probe
    {
        kommpot::http_device_identification identification;

        /**
         * @brief the stored strip whose MAC the answering host must have.
         */
        std::shared_ptr<power_strip_base> device;
    };

    auto last_address_probes(const std::vector<std::shared_ptr<power_strip_base>> &database,
        const sokketter::device_filter &filter) -> std::vector<last_address_probe>;

    /**
     * @brief creates and initializes the strip a found connection belongs to.
     * @return nullptr if no model matches or the strip does not answer.
     */
    auto create(std::shared_ptr<kommpot::device_communication> communication,
        const persist_function &persist) -> std::shared_ptr<power_strip_base>;

    /**
     * @brief the model stored under the given name in devices.json, or nullptr.
     */
    auto find(const std::string &storage_key) -> const supported_model *;
} // namespace power_strip_models

#endif // POWER_STRIP_MODELS_H
