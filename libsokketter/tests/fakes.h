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
        /**
         * @brief the USB product id; the default is an Energenie EG-PMS2.
         */
        uint16_t product_id = 0xfd15; // Energenie EG-PMS2

        /**
         * @brief the USB port the strip is plugged into.
         */
        std::string port = "1:2:3";

        /**
         * @brief the serial number the strip reports.
         */
        std::array<uint8_t, 5> serial = {0x01, 0x01, 0x4f, 0xc9, 0x24};

        /**
         * @brief the number of sockets.
         */
        size_t socket_count = 4;

        /**
         * @brief false while the strip is unplugged: searches do not find it.
         */
        std::atomic_bool present = true;

        /**
         * @brief while set, opening a connection fails.
         */
        std::atomic_bool fail_open = false;

        /**
         * @brief while set, every transfer fails.
         */
        std::atomic_bool fail_transfer = false;

        /**
         * @brief guards states and writes.
         */
        std::mutex mutex;

        /**
         * @brief the socket states, true for on.
         */
        std::vector<bool> states = std::vector<bool>(4, false);

        /**
         * @brief value and payload of every write, in order.
         */
        std::vector<std::pair<uint16_t, std::array<uint8_t, 5>>> writes;

        /**
         * @brief while set, a write waits until it is cleared.
         */
        std::atomic_bool hold_writes = false;

        /**
         * @brief the number of writes waiting because of hold_writes.
         */
        std::atomic_int writes_waiting = 0;

        /**
         * @brief copies the recorded writes under the mutex.
         * @return value and payload of every write so far, in order.
         */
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
        /**
         * @brief the IP address the strip answers at; change it with set_address().
         */
        std::string address = "192.168.1.20";

        /**
         * @brief the MAC address, the strip's identity.
         */
        std::string mac = "88:B6:27:00:00:01";

        /**
         * @brief the password the web interface accepts.
         */
        std::string password = "secret";

        /**
         * @brief false while the strip is switched off: nothing finds it.
         */
        std::atomic_bool present = true;

        /**
         * @brief while set, opening a connection fails.
         */
        std::atomic_bool fail_open = false;

        /**
         * @brief while set, every request fails.
         */
        std::atomic_bool fail_requests = false;

        /**
         * @brief answers only a probe of its address, not the network-wide search.
         */
        std::atomic_bool hidden_from_search = false;

        /**
         * @brief guards address, states and requests.
         */
        std::mutex mutex;

        /**
         * @brief the socket states, true for on.
         */
        std::vector<bool> states = std::vector<bool>(4, false);

        /**
         * @brief "METHOD path body" of every request, in order.
         */
        std::vector<std::string> requests;

        /**
         * @brief copies the recorded requests under the mutex.
         * @return "METHOD path body" of every request so far, in order.
         */
        auto recorded_requests() -> std::vector<std::string>
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return requests;
        }

        /**
         * @brief forgets the recorded requests.
         */
        auto clear_requests() -> void
        {
            const std::lock_guard<std::mutex> lock(mutex);
            requests.clear();
        }

        /**
         * @brief moves the strip to another address.
         * @param new_address the IP address it answers at from now on.
         */
        auto set_address(const std::string &new_address) -> void
        {
            const std::lock_guard<std::mutex> lock(mutex);
            address = new_address;
        }

        /**
         * @brief reads the address under the mutex.
         * @return the IP address the strip answers at.
         */
        auto current_address() -> std::string
        {
            const std::lock_guard<std::mutex> lock(mutex);
            return address;
        }
    };

    /**
     * @brief reads the USB transfer statistics.
     * @return the highest number of USB transfers seen at the same time, over all USB hosts.
     */
    auto max_concurrent_usb_transfers() -> int;

    /**
     * @brief starts the USB transfer statistics afresh.
     */
    auto reset_usb_transfer_statistics() -> void;

    /**
     * @brief creates a connection to a simulated USB strip, as a search would find it.
     * @param host the simulated strip.
     * @return a new, closed connection.
     */
    auto make_usb_communication(const std::shared_ptr<usb_host> &host)
        -> std::shared_ptr<kommpot::device_communication>;

    /**
     * @brief creates a connection to a simulated LAN strip, as a search would find it.
     * @param host the simulated strip.
     * @param address the address the connection goes to.
     * @return a new, closed connection.
     */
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
        /**
         * @brief releases held searches and joins their threads.
         */
        ~search() override;

        /**
         * @brief counts the start.
         * @return start_result.
         */
        auto start() -> bool override;

        /**
         * @brief like kommpot::deinitialize(): releases held searches and waits for them; blocking
         * searches are released too.
         */
        auto stop() -> void override;

        /**
         * @brief finds the present simulated strips that match.
         * @param identifications what to search for.
         * @return new connections to the matching strips.
         */
        auto find(const std::vector<kommpot::device_identification> &identifications)
            -> communications override;

        /**
         * @brief finds the matching strips on a thread of its own.
         * @param identifications what to search for.
         * @param device_cb receives the connections to the matching strips.
         * @param status_cb receives COMPLETED, unless skip_completion was set.
         */
        auto find_async(const std::vector<kommpot::device_identification> &identifications,
            kommpot::device_callback device_cb, kommpot::status_callback status_cb)
            -> void override;

        /**
         * @brief the simulated USB strips.
         */
        std::vector<std::shared_ptr<usb_host>> usb_hosts;

        /**
         * @brief the simulated LAN strips.
         */
        std::vector<std::shared_ptr<lan_host>> lan_hosts;

        /**
         * @brief what start() returns.
         */
        bool start_result = true;

        /**
         * @brief the number of start() calls.
         */
        std::atomic_int starts = 0;

        /**
         * @brief the number of stop() calls.
         */
        std::atomic_int stops = 0;

        /**
         * @brief the number of find_async() calls that searched.
         */
        std::atomic_int async_searches = 0;

        /**
         * @brief the number of find_async() calls ignored, as kommpot does, because another one
         * was still running.
         */
        std::atomic_int ignored_async_searches = 0;

        /**
         * @brief the number of find() calls.
         */
        std::atomic_int find_calls = 0;

        /**
         * @brief holds or releases the asynchronous searches.
         * @param hold while true, an asynchronous search waits before it reports anything.
         */
        auto hold_async(bool hold) -> void;

        /**
         * @brief waits until this many asynchronous searches have started.
         * @param count the number of find_async() calls to wait for.
         * @param timeout how long to wait at most.
         * @return true if the searches started in time.
         */
        auto wait_for_async_searches(
            int count, std::chrono::milliseconds timeout = std::chrono::seconds(10)) -> bool;

        /**
         * @brief holds or releases the blocking searches.
         * @param hold while true, find() waits before it searches.
         */
        auto hold_blocking(bool hold) -> void;

        /**
         * @brief the number of find() calls waiting because of hold_blocking().
         */
        std::atomic_int blocking_waiting = 0;

        /**
         * @brief searches scheduled while this is set never report COMPLETED, and keep the fake
         * busy until stop(), like a kommpot search that never ends.
         */
        std::atomic_bool skip_completion = false;

        /**
         * @brief while set, a search that reported COMPLETED does not end yet, so that a search
         * requested meanwhile is ignored, as kommpot does in that short window.
         * @param hold true to keep searches from ending; false to let them end.
         */
        auto hold_after_completion(bool hold) -> void;

    private:
        /**
         * @brief guards the holds, the stopping flag and the threads.
         */
        std::mutex m_mutex;

        /**
         * @brief wakes held searches and waiters.
         */
        std::condition_variable m_cv;

        /**
         * @brief true while asynchronous searches are held.
         */
        bool m_hold = false;

        /**
         * @brief true while blocking searches are held.
         */
        bool m_hold_blocking = false;

        /**
         * @brief true while an asynchronous search runs; guarded by m_mutex.
         */
        bool m_is_async_running = false;

        /**
         * @brief set by hold_after_completion().
         */
        bool m_hold_after_completion = false;

        /**
         * @brief finds the present simulated strips that match, without counting or holding.
         * @param identifications what to search for.
         * @return new connections to the matching strips.
         */
        auto find_matching(const std::vector<kommpot::device_identification> &identifications)
            -> communications;

        /**
         * @brief true once stop() released the held searches.
         */
        bool m_stopping = false;

        /**
         * @brief the threads of the asynchronous searches.
         */
        std::vector<std::thread> m_threads;
    };
} // namespace fakes

#endif // LIBSOKKETTER_TESTS_FAKES_H
