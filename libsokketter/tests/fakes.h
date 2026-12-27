#ifndef LIBSOKKETTER_TESTS_FAKES_H
#define LIBSOKKETTER_TESTS_FAKES_H

#pragma once

#include <device_search.h>

#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fakes {
    /**
     * @brief state of a simulated USB power strip; every search creates new connections to it,
     * as kommpot does.
     */
    struct usb_host
    {
        uint16_t product_id = 0xfd15; // Energenie EG-PMS2
        std::string port = "1:2:3";
        std::array<uint8_t, 5> serial = {0x01, 0x01, 0x4f, 0xc9, 0x24};
        size_t socket_count = 4;

        std::atomic_bool present = true;
        std::atomic_bool fail_open = false;
        std::atomic_bool fail_transfer = false;

        std::mutex mutex;
        std::vector<bool> states = std::vector<bool>(4, false);

        /** @brief value and payload of every write, in order. */
        std::vector<std::pair<uint16_t, std::array<uint8_t, 5>>> writes;

        /** @brief while set, a write waits until it is cleared. */
        std::atomic_bool hold_writes = false;
        std::atomic_int writes_waiting = 0;

        auto recorded_writes() -> std::vector<std::pair<uint16_t, std::array<uint8_t, 5>>>
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return writes;
        }
    };

    /**
     * @brief state of a simulated Energenie LAN power strip.
     */
    struct lan_host
    {
        std::string address = "192.168.1.20";
        std::string mac = "88:B6:27:00:00:01";
        std::string password = "secret";

        std::atomic_bool present = true;
        std::atomic_bool fail_open = false;
        std::atomic_bool fail_requests = false;

        /** @brief answers only a probe of its address, not the network-wide search. */
        std::atomic_bool hidden_from_search = false;

        std::mutex mutex;
        std::vector<bool> states = std::vector<bool>(4, false);

        /** @brief "METHOD path body" of every request, in order. */
        std::vector<std::string> requests;

        auto recorded_requests() -> std::vector<std::string>
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return requests;
        }

        auto clear_requests() -> void
        {
            const std::lock_guard<std::mutex> lock(mutex);
            requests.clear();
        }

        auto set_address(const std::string &new_address) -> void
        {
            const std::lock_guard<std::mutex> lock(mutex);
            address = new_address;
        }

        auto current_address() -> std::string
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return address;
        }
    };

    /** @brief highest number of USB transfers seen at the same time, over all USB hosts. */
    auto max_concurrent_usb_transfers() -> int;
    auto reset_usb_transfer_statistics() -> void;

    auto make_usb_communication(const std::shared_ptr<usb_host> &host)
        -> std::shared_ptr<kommpot::device_communication>;
    auto make_lan_communication(const std::shared_ptr<lan_host> &host, const std::string &address)
        -> std::shared_ptr<kommpot::device_communication>;

    /**
     * @brief device search over simulated hosts, standing in for kommpot.
     *
     * Asynchronous searches run on a thread of their own, like kommpot's, and can be held at their
     * start to simulate a slow network.
     */
    class search : public device_search
    {
    public:
        ~search() override;

        auto start() -> bool override;
        auto stop() -> void override;
        auto find(const std::vector<kommpot::device_identification> &identifications)
            -> communications override;
        auto find_async(const std::vector<kommpot::device_identification> &identifications,
            kommpot::device_callback device_cb, kommpot::status_callback status_cb)
            -> void override;

        std::vector<std::shared_ptr<usb_host>> usb_hosts;
        std::vector<std::shared_ptr<lan_host>> lan_hosts;

        bool start_result = true;
        std::atomic_int starts = 0;
        std::atomic_int stops = 0;
        std::atomic_int async_searches = 0;
        std::atomic_int find_calls = 0;

        /** @brief while set, an asynchronous search waits before it reports anything. */
        auto hold_async(bool hold) -> void;
        /** @brief waits until this many asynchronous searches have started. */
        auto wait_for_async_searches(
            int count, std::chrono::milliseconds timeout = std::chrono::seconds(10)) -> bool;
        /** @brief searches scheduled while this is set never report COMPLETED. */
        std::atomic_bool skip_completion = false;

    private:
        std::mutex m_mutex;
        std::condition_variable m_cv;
        bool m_hold = false;
        bool m_stopping = false;
        std::vector<std::thread> m_threads;
    };
} // namespace fakes

#endif // LIBSOKKETTER_TESTS_FAKES_H
