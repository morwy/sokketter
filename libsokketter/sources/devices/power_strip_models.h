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
    /**
     * @brief what is fixed about the model.
     */
    power_strip_model model;

    /**
     * @brief what to search for, and what a found connection must match.
     */
    kommpot::device_identification identification;

    /**
     * @brief creates a detached strip of this model.
     */
    std::shared_ptr<power_strip_base> (*create)(
        const power_strip_model &model, persist_function persist);
};

/**
 * @brief lists the supported models.
 */
namespace power_strip_models {
    /**
     * @brief the table of supported models.
     * @return every supported model, in the order searches use them.
     */
    auto all() -> const std::vector<supported_model> &;

    /**
     * @brief what to search for to find the models the filter allows.
     * @param filter the buses to search.
     * @return one identification per model on an included bus.
     */
    auto search_identifications(const sokketter::device_filter &filter)
        -> std::vector<kommpot::device_identification>;

    /**
     * @brief a look at the last known address of a stored network strip.
     */
    struct last_address_probe
    {
        /**
         * @brief what to look for at the last known address.
         */
        kommpot::http_device_identification identification;

        /**
         * @brief the stored strip whose MAC the answering host must have.
         */
        std::shared_ptr<power_strip_base> device;
    };

    /**
     * @brief the probes of the last known addresses of the stored network strips.
     * @param database the stored strips.
     * @param filter the buses to search; strips on other buses get no probe.
     * @return one probe per stored network strip with a known address and identity.
     */
    auto last_address_probes(const std::vector<std::shared_ptr<power_strip_base>> &database,
        const sokketter::device_filter &filter) -> std::vector<last_address_probe>;

    /**
     * @brief creates and initializes the strip a found connection belongs to.
     * @param communication the connection a search found.
     * @param persist saves the device database the strip will belong to.
     * @return nullptr if no model matches or the strip does not answer.
     */
    auto create(std::shared_ptr<kommpot::device_communication> communication,
        const persist_function &persist) -> std::shared_ptr<power_strip_base>;

    /**
     * @brief finds a model by its name in devices.json.
     * @param storage_key the stored name.
     * @return the model, or nullptr if no supported model has that name.
     */
    auto find(const std::string &storage_key) -> const supported_model *;
} // namespace power_strip_models

#endif // POWER_STRIP_MODELS_H
