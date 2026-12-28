#include "device_enumerator.h"

#include <devices/power_strip_base.h>
#include <devices/power_strip_models.h>
#include <logging.h>

#include <algorithm>
#include <type_traits>
#include <utility>

namespace {
    /**
     * @brief converts the registry's list to the one the public callbacks receive.
     * @param strips the registry's list.
     * @return the same strips, as public power strips.
     */
    auto to_public(const device_registry::strips &strips)
        -> std::vector<std::shared_ptr<sokketter::power_strip>>
    {
        return std::vector<std::shared_ptr<sokketter::power_strip>>(strips.begin(), strips.end());
    }

    /**
     * @brief removes the strips the filter leaves out.
     * @param strips the list to filter.
     * @param filter the buses to keep.
     * @return the strips on the included buses, in the same order.
     */
    auto only_included(std::vector<std::shared_ptr<sokketter::power_strip>> strips,
        const sokketter::device_filter &filter)
        -> std::vector<std::shared_ptr<sokketter::power_strip>>
    {
        strips.erase(std::remove_if(strips.begin(), strips.end(),
                         [&filter](const std::shared_ptr<sokketter::power_strip> &strip) {
                             return !filter.includes(strip->info().bus);
                         }),
            strips.end());

        return strips;
    }

    /**
     * @brief true while this thread runs an application's search callback.
     */
    thread_local bool t_in_search_callback = false;

    /**
     * @brief marks this thread as running an application's search callback for as long as it
     * lives.
     */
    struct search_callback_scope
    {
        /**
         * @brief marks the thread.
         */
        search_callback_scope()
            : m_previous(t_in_search_callback)
        {
            t_in_search_callback = true;
        }

        /**
         * @brief restores the previous mark.
         */
        ~search_callback_scope()
        {
            t_in_search_callback = m_previous;
        }

        /**
         * @brief not copyable: the mark is restored once.
         */
        search_callback_scope(const search_callback_scope &) = delete;

        /**
         * @brief not copyable: the mark is restored once.
         */
        auto operator=(const search_callback_scope &) -> search_callback_scope & = delete;

    private:
        /**
         * @brief the mark before this scope.
         */
        bool m_previous = false;
    };

    /**
     * @brief wraps an application's callback, so that the library knows when it runs inside one.
     * @tparam callback the callback's type.
     * @param inner the application's callback; may be empty.
     * @return the wrapped callback, or an empty one if inner is empty.
     */
    template<typename callback>
    auto marked(callback inner) -> callback
    {
        if (!inner)
        {
            return nullptr;
        }

        return [inner = std::move(inner)](auto &&...arguments) {
            const search_callback_scope scope;

            /**
             * @attention an exception must not leave an application's callback: on kommpot's
             * thread it would skip the end of kommpot's search, and every later search would wait
             * for it in vain.
             */
            try
            {
                inner(std::forward<decltype(arguments)>(arguments)...);
            }
            catch (const std::exception &exception)
            {
                SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "A search callback threw an exception: {}.",
                    exception.what());
            }
            catch (...)
            {
                SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "A search callback threw an exception.");
            }
        };
    }
} // namespace

device_enumerator::device_enumerator(
    device_search &search, device_registry &registry, std::chrono::milliseconds completion_timeout)
    : m_search(search)
    , m_registry(registry)
    , m_completion_timeout(completion_timeout)
{}

device_enumerator::~device_enumerator()
{
    stop();
}

auto device_enumerator::stop() -> void
{
    /**
     * @brief from now on no request is queued or started, and callbacks kommpot still delivers
     * are dropped.
     */
    {
        const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);
        m_is_stopped = true;
        m_has_pending_request = false;
        m_pending_request = nullptr;
        m_search_idle_cv.notify_all();
    }

    /**
     * @brief the search thread may be blocked waiting for a kommpot completion that can no
     * longer arrive while the core is being torn down, so the wait is cut short before joining
     * the thread. The flag is set and the wait notified under the completion mutex, so that the
     * search thread cannot miss the wake-up in the window between evaluating its wait predicate
     * and actually going to sleep.
     */
    {
        const std::lock_guard<std::mutex> completion_lock(m_enumeration_completion_mutex);
        m_search_thread_abort = true;
        m_enumeration_completion_cv.notify_all();
    }

    /**
     * @attention the thread is joined without m_search_thread_mutex held: a callback on the
     * search thread may call start(), which takes that mutex, and then returns at once since the
     * enumerator is stopped.
     */
    std::thread search_thread;
    {
        const std::lock_guard<std::mutex> thread_lock(m_search_thread_mutex);
        search_thread = std::move(m_search_thread);
    }

    if (search_thread.joinable())
    {
        search_thread.join();
    }

    /**
     * @brief a blocking search, or a callback on kommpot's thread, may still be running; both
     * reach the registry and the search layer, which are torn down after this returns.
     */
    std::unique_lock<std::mutex> pending_lock(m_enumeration_pending_mutex);
    m_search_idle_cv.wait(
        pending_lock, [this]() { return m_active_callbacks == 0 && !m_blocking_run; });
}

auto device_enumerator::resume() -> void
{
    {
        const std::lock_guard<std::mutex> completion_lock(m_enumeration_completion_mutex);
        m_search_thread_abort = false;

        /**
         * @brief the search layer was stopped and started again, so no search of it still runs.
         */
        m_completed_generation = m_enumeration_generation;
        m_waiting_generation = 0;
    }

    const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);
    m_is_stopped = false;
}

device_enumerator::callback_scope::callback_scope(device_enumerator &enumerator)
    : m_enumerator(enumerator)
    , entered(enumerator.enter_callback())
{}

device_enumerator::callback_scope::~callback_scope()
{
    if (entered)
    {
        m_enumerator.leave_callback();
    }
}

auto device_enumerator::enter_callback() -> bool
{
    const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);
    if (m_is_stopped)
    {
        return false;
    }

    ++m_active_callbacks;
    return true;
}

auto device_enumerator::leave_callback() -> void
{
    const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);
    --m_active_callbacks;
    m_search_idle_cv.notify_all();
}

auto device_enumerator::wait_for_earlier_searches() -> bool
{
    std::unique_lock<std::mutex> completion_lock(m_enumeration_completion_mutex);
    const bool is_idle =
        m_enumeration_completion_cv.wait_for(completion_lock, m_completion_timeout, [this]() {
            return m_completed_generation == m_enumeration_generation || m_search_thread_abort;
        });

    if (!is_idle)
    {
        /**
         * @attention kommpot ignores a search requested in the short time between reporting
         * COMPLETED and ending its search, and an ignored search never completes. It is therefore
         * given up as finished here, so that the next search runs instead of waiting for it
         * forever; a search that really still runs makes the next one wait again.
         */
        SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
            "An earlier device search is still running after {} ms; it is given up.",
            m_completion_timeout.count());
        m_completed_generation = m_enumeration_generation;
    }

    return !m_search_thread_abort;
}

auto device_enumerator::run(const sokketter::device_filter &filter)
    -> std::vector<std::shared_ptr<sokketter::power_strip>>
{
    /**
     * @attention a search callback runs while its search is not over yet: waiting for that search
     * here would never end, so a callback gets the known strips without a new search.
     */
    if (t_in_search_callback)
    {
        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
            "A device search was requested from a search callback; returning the known devices "
            "without searching.");
        return only_included(to_public(m_registry.snapshot()), filter);
    }

    /**
     * @brief only one search runs at a time: a blocking search waits for a running background
     * search, and a background search requested meanwhile waits for the blocking one. Otherwise
     * each would detach the strips that only the other one found.
     */
    {
        std::unique_lock<std::mutex> pending_lock(m_enumeration_pending_mutex);
        m_search_idle_cv.wait(pending_lock,
            [this]() { return m_is_stopped || (!m_search_running && !m_blocking_run); });

        if (m_is_stopped)
        {
            pending_lock.unlock();
            SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                "A device search was requested while the library is stopped; returning the known "
                "devices without searching.");
            return only_included(to_public(m_registry.snapshot()), filter);
        }

        m_blocking_run = true;
    }

    /**
     * @brief ends the blocking search however run_blocking() returns.
     */
    struct blocking_run_scope
    {
        /**
         * @brief the enumerator whose blocking search runs.
         */
        device_enumerator &enumerator;

        /**
         * @brief ends the blocking search and starts a background search that waited for it.
         */
        ~blocking_run_scope()
        {
            enumerator.finish_blocking_run();
        }
    };
    const blocking_run_scope scope{*this};

    return run_blocking(filter);
}

auto device_enumerator::finish_blocking_run() -> void
{
    const std::lock_guard<std::mutex> thread_lock(m_search_thread_mutex);

    std::shared_ptr<const enumeration_request> next = nullptr;
    {
        const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);

        m_blocking_run = false;

        if (m_has_pending_request && !m_is_stopped)
        {
            next = std::move(m_pending_request);
            m_search_running = true;
        }

        m_has_pending_request = false;
        m_search_idle_cv.notify_all();
    }

    if (next != nullptr)
    {
        launch_search_thread_locked(next);
    }
}

auto device_enumerator::run_blocking(const sokketter::device_filter &filter)
    -> std::vector<std::shared_ptr<sokketter::power_strip>>
{
    /**
     * @brief mirrors the asynchronous path's snapshot discipline: the (blocking, multi-second)
     * network I/O runs without the database mutex held, and the mutex is taken only to read a
     * snapshot, to integrate discovered devices, and to copy the result out. Concurrent
     * lookups therefore never queue behind a network operation, and the database mutex is never
     * nested above a device's communication mutex while the network I/O runs.
     */
    const auto database_snapshot = m_registry.snapshot();

    /**
     * @brief stored network devices answer first at their last known addresses, the regular
     * search below is performed regardless so that new devices are always discovered. The
     * probe runs against the snapshot: it only calls into the shared device objects, without
     * touching the database vector itself.
     */
    std::set<std::string> handled_ids;
    const bool probe_changed = probe_last_known_addresses(database_snapshot, filter, handled_ids);

    if (probe_changed)
    {
        m_registry.save();
    }

    const auto supported_devices = power_strip_models::search_identifications(filter);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Supported devices: {}.", supported_devices.size());

    /**
     * @attention a search abandoned by the completion timeout may still run in kommpot; this one
     * waits for it, so that both never run at the same time.
     */
    (void)wait_for_earlier_searches();

    auto communications = m_search.find(supported_devices);

    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Connected devices: {}.", communications.size());

    /**
     * @brief the integration of discovered devices (create_and_reattach, appending under the
     * database mutex, persisting, the detach sweep and the sorted copy-out) is identical to the
     * asynchronous path's contract, so this blocking overload delegates to
     * @ref new_devices_received rather than hand-rolling a second copy of that chore that would
     * have to be kept in lockstep. The callback here is not delivered concurrently, so a simple
     * capture of the result vector is enough.
     */
    std::vector<std::shared_ptr<sokketter::power_strip>> result;
    new_devices_received(communications, handled_ids, filter,
        [&result](std::vector<std::shared_ptr<sokketter::power_strip>> &devices_copy) {
            result = std::move(devices_copy);
        });

    return only_included(std::move(result), filter);
}

auto device_enumerator::start(const sokketter::device_filter &filter,
    sokketter::device_callback device_cb, sokketter::status_callback status_cb) -> void
{
    /**
     * @brief the enumeration (probing last known addresses and the kommpot search) performs
     * blocking network I/O with multi-second timeouts, so it runs on a dedicated worker thread;
     * the calling thread (e.g. the Qt GUI thread) returns immediately and results are delivered
     * through the callbacks bound to this request (the run context), so that a new request can
     * never overwrite (or race with) the callbacks of a run that is still delivering results.
     *
     * The thread mutex is the outer lock here: no lock is ever held while acquiring
     * m_search_thread_mutex except m_search_thread_mutex itself, which keeps a consistent lock
     * order with the search thread (which only ever acquires the pending mutex) and
     * deinitialize (which only ever acquires the thread mutex).
     */
    const std::lock_guard<std::mutex> thread_lock(m_search_thread_mutex);

    std::shared_ptr<enumeration_request> request;
    {
        const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);

        if (m_is_stopped)
        {
            SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                "A device search was requested while the library is stopped; it is not run.");
            return;
        }

        request = std::make_shared<enumeration_request>(enumeration_request{
            filter, marked(std::move(device_cb)), marked(std::move(status_cb))});

        /**
         * @brief a request arriving while an enumeration is running is not dropped but stored as
         * the pending one: the latest request wins and is executed exactly once when the running
         * enumeration completes, so that a refresh request is never silently swallowed. The
         * search thread checks for a pending request under this same mutex right before clearing
         * m_search_running, so that a request arriving just as an enumeration ends cannot slip
         * through the running check and get lost.
         */
        if (m_search_running || m_blocking_run)
        {
            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "Device enumeration is already running, the request will be executed as soon as "
                "the ongoing enumeration completes.");

            m_pending_request = request;
            m_has_pending_request = true;
            return;
        }

        m_search_running = true;
    }

    launch_search_thread_locked(request);
}

auto device_enumerator::launch_search_thread_locked(
    const std::shared_ptr<const enumeration_request> &request) -> void
{
    /**
     * @brief the previous enumeration has already finished (m_search_running was false), so
     * joining its thread is immediate and only reclaims the thread object.
     */
    if (m_search_thread.joinable())
    {
        m_search_thread.join();
    }

    m_search_thread = std::thread([this, request]() {
        std::shared_ptr<const enumeration_request> current_request = request;

        /**
         * @brief the search thread stays alive for the whole enumeration (run_enumeration
         * returns only once kommpot reported completion) and executes a request that was queued
         * meanwhile next, so that exactly one enumeration runs at a time and no request is ever
         * lost or silently swallowed.
         */
        while (true)
        {
            run_enumeration(current_request);

            const std::lock_guard<std::mutex> pending_lock(m_enumeration_pending_mutex);

            /**
             * @brief during shutdown the pending request is discarded, since its callbacks must
             * not be called anymore while the core is being torn down.
             */
            if (!m_is_stopped && m_has_pending_request)
            {
                current_request = std::move(m_pending_request);
                m_has_pending_request = false;
                continue;
            }

            m_has_pending_request = false;
            m_search_running = false;
            m_search_idle_cv.notify_all();
            break;
        }
    });
}

auto device_enumerator::run_enumeration(const std::shared_ptr<const enumeration_request> &request)
    -> void
{
    /**
     * @brief identities re-attached via their last known address during this enumeration run;
     * kept per-run and shared with the kommpot callbacks, so that the set of a new run cannot
     * race with the one of a previous run whose kommpot enumeration thread may still be
     * executing.
     */
    const auto handled_ids = std::make_shared<std::set<std::string>>();

    /**
     * @brief stored devices of the types the request does not search for (e.g. a bus whose search
     * was switched off during the session) are detached, so that they show as offline and cannot
     * be used, exactly like after a restart, where they are never attached in the first place.
     * The device list is delivered right away when this changed a device's state, and always
     * when the request searches for nothing at all, since no search follows that would deliver it.
     */
    sokketter::device_filter excluded;
    excluded.usb = !request->filter.usb;
    excluded.ethernet = !request->filter.ethernet;
    const bool searches_nothing = !request->filter.usb && !request->filter.ethernet;

    {
        const auto detached = m_registry.detach_missing(excluded, {});

        if ((detached.has_detached || searches_nothing) && request->device_cb)
        {
            auto devices_copy = to_public(detached.devices);
            request->device_cb(devices_copy);
        }
    }

    if (searches_nothing)
    {
        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::COMPLETED);
        }

        return;
    }

    if (request->filter.usb)
    {
        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_USB_DEVICES);
        }

        sokketter::device_filter usb_filter;
        usb_filter.ethernet = false;

        const auto supported_usb_devices = power_strip_models::search_identifications(usb_filter);

        const auto usb_devices = m_search.find(supported_usb_devices);
        new_devices_received(usb_devices, *handled_ids, usb_filter, request->device_cb);

        /**
         * @brief the blocking kommpot USB search reports no statuses of its own, and the
         * asynchronous ethernet path below is the only place that forwards a COMPLETED status.
         * When the ethernet enumeration is not part of this request, report the completion here,
         * so that the caller stops showing the enumeration feedback instead of staying stuck on
         * the USB lookup status.
         */
        const bool ethernet_enumeration_follows = request->filter.ethernet;

        if (!ethernet_enumeration_follows && request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::COMPLETED);
        }
    }

    if (request->filter.ethernet)
    {
        /**
         * @brief report that the enumeration started before the (potentially slow) last known
         * address probe, so that the caller shows feedback immediately instead of only after
         * the probe times out. This is sokketter's own status (not a kommpot one), emitted
         * directly on the run's status callback.
         */
        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::LOOKING_FOR_KNOWN_ETHERNET_DEVICES);
        }

        sokketter::device_filter eth_filter;
        eth_filter.usb = false;

        /**
         * @brief stored network devices answer first at their last known addresses, the regular
         * search is performed regardless so that new devices are always discovered.
         *
         * The probe performs blocking network I/O and does not modify the structure of the
         * database, so it runs against a snapshot of the stored device pointers taken under
         * the database mutex, instead of holding that mutex across the (multi-second) probe
         * and stalling concurrent lookups.
         */
        /**
         * @attention kommpot ignores a search while an earlier one runs, so a search abandoned by
         * the completion timeout is waited for first, before the probe, so that kommpot has ended
         * it by the time the search below starts. If it still runs, this run's network search is
         * skipped rather than silently ignored by kommpot.
         */
        if (!wait_for_earlier_searches())
        {
            if (!m_search_thread_abort && request->status_cb)
            {
                request->status_cb(sokketter::enumeration_status::COMPLETED);
            }
            return;
        }

        const auto database_snapshot = m_registry.snapshot();

        if (probe_last_known_addresses(database_snapshot, eth_filter, *handled_ids))
        {
            m_registry.save();
        }

        /**
         * @brief stored network devices that did not answer at their last known addresses during
         * the (fast) probe are detached right away, so that a device disconnected manually shows
         * as offline immediately instead of only after the (slow) full ethernet search completes.
         * A device that answered the probe - even at a different or normalized address - is
         * already recorded in @ref handled_ids by @ref probe_last_known_addresses and is left
         * connected; a device that did not answer is detached here and, if it comes back online,
         * reattached by the full search below.
         *
         * @attention the callback receives a copy of the device pointers taken under the same lock
         * as the detach sweep, so that the detached state is guaranteed to be visible in the
         * snapshot delivered to the caller.
         */
        auto devices_copy = to_public(m_registry.detach_missing(eth_filter, *handled_ids).devices);

        if (request->device_cb)
        {
            request->device_cb(devices_copy);
        }

        const auto supported_eth_devices = power_strip_models::search_identifications(eth_filter);

        SPDLOG_LOGGER_DEBUG(
            SOKKETTER_LOGGER, "Supported devices: {}.", supported_eth_devices.size());

        if (request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        }

        /**
         * @brief claim a new completion generation before scheduling the asynchronous kommpot
         * search, so that the wait below observes the completion of this run only, and a late
         * completion from a previous run whose wait was abandoned cannot complete this run early.
         */
        uint64_t generation = 0;
        {
            const std::lock_guard<std::mutex> completion_lock(m_enumeration_completion_mutex);
            generation = ++m_enumeration_generation;
            m_waiting_generation = generation;
        }

        /**
         * @brief both callbacks run on kommpot's thread: they are counted, so that stop() waits
         * for them, and dropped once the enumerator is stopped.
         */
        m_search.find_async(
            supported_eth_devices,
            [this, request, handled_ids, eth_filter, generation](auto communications) {
                const callback_scope scope(*this);
                if (!scope.entered)
                {
                    return;
                }

                /**
                 * @attention found devices of an abandoned search are dropped: its handled ids
                 * are out of date, so integrating them would detach strips a later search found.
                 */
                {
                    const std::lock_guard<std::mutex> completion_lock(
                        m_enumeration_completion_mutex);
                    if (m_waiting_generation != generation)
                    {
                        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                            "Dropping the devices found by an abandoned device search.");
                        return;
                    }
                }

                new_devices_received(communications, *handled_ids, eth_filter, request->device_cb);
            },
            [this, request, generation](kommpot::enumeration_status status) {
                {
                    const callback_scope scope(*this);
                    bool is_current = false;
                    {
                        const std::lock_guard<std::mutex> completion_lock(
                            m_enumeration_completion_mutex);
                        is_current = m_waiting_generation == generation;
                    }

                    /**
                     * @attention an abandoned search already reported COMPLETED to the
                     * application when its wait was given up, so its late statuses are dropped.
                     */
                    if (scope.entered && is_current)
                    {
                        new_status_received(status, request->status_cb);
                    }
                }

                /**
                 * @attention the completion is recorded even once the enumerator is stopped, so
                 * that a later run knows kommpot's search is over.
                 */
                if (status == kommpot::enumeration_status::COMPLETED)
                {
                    const std::lock_guard<std::mutex> completion_lock(
                        m_enumeration_completion_mutex);
                    m_completed_generation = generation;
                    m_enumeration_completion_cv.notify_all();
                }
            });

        /**
         * @brief the kommpot enumeration is asynchronous and runs on kommpot's own thread, so
         * the search thread waits here for its completion instead of ending early:
         * m_search_running then covers the whole enumeration from start to finish.
         *
         * This also prevents a rerun of a debounced request from being swallowed by kommpot's
         * overlapping-enumeration guard: kommpot only releases that guard a few instructions
         * after delivering the completion status, while re-entering this point takes orders of
         * magnitude longer (the completion wait wake-up plus the last known address probe, which
         * always runs before the next kommpot search).
         *
         * The wait is cut short when the core is being deinitialized, since the communication
         * layers are about to be torn down and the completion might never arrive. The timeout is
         * a last-resort safety net, so that an enumeration that never reports completion cannot
         * wedge every later one. A wait abandoned by the timeout leaves the kommpot enumeration
         * running: its found devices are dropped, and the next run waits for its completion
         * before it searches.
         */
        bool is_abandoned = false;
        {
            std::unique_lock<std::mutex> completion_lock(m_enumeration_completion_mutex);
            if (!m_enumeration_completion_cv.wait_for(
                    completion_lock, m_completion_timeout, [this, generation]() {
                        return m_completed_generation == generation || m_search_thread_abort;
                    }))
            {
                SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER,
                    "The kommpot enumeration did not report completion within {} ms, abandoning "
                    "the wait.",
                    m_completion_timeout.count());
                is_abandoned = !m_search_thread_abort;
            }

            m_waiting_generation = 0;
        }

        /**
         * @attention a search kommpot ignored never reports COMPLETED, so the application hears
         * it here; the abandoned search's own statuses are dropped from now on.
         */
        if (is_abandoned && request->status_cb)
        {
            request->status_cb(sokketter::enumeration_status::COMPLETED);
        }
    }
}

auto device_enumerator::new_devices_received(
    std::vector<std::shared_ptr<kommpot::device_communication>> communications,
    std::set<std::string> &handled_ids, const sokketter::device_filter &searched,
    const sokketter::device_callback &device_cb) -> void
{
    SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER, "Connected devices: {}.", communications.size());

    /**
     * @brief this runs on an enumeration thread and performs the blocking device I/O (creating
     * the fresh devices and reattaching the stored ones) before the database mutex is taken, so
     * that concurrent lookups never queue behind it; the integration under the mutex below only
     * appends the new devices, sorts the database and saves it at most once per run.
     */
    device_registry::strips new_devices;
    const bool needs_save = create_and_reattach(communications, handled_ids, new_devices);

    auto devices_copy =
        to_public(m_registry.integrate(std::move(new_devices), searched, handled_ids, needs_save));

    /**
     * @brief the callback is invoked without the database mutex held, with its own copy of
     * the device pointers, so that a callback that queries the database itself cannot
     * deadlock on it.
     */
    if (device_cb)
    {
        device_cb(devices_copy);
    }
}

auto device_enumerator::create_and_reattach(
    const std::vector<std::shared_ptr<kommpot::device_communication>> &communications,
    std::set<std::string> &handled_ids, device_registry::strips &new_devices) -> bool
{
    /**
     * @brief the stored devices are reached through a snapshot taken briefly under the database
     * mutex, so that the blocking device I/O below never runs while that mutex is held; the
     * probe path (probe_last_known_addresses) reattaches stored devices the same way.
     */
    const auto database_snapshot = m_registry.snapshot();

    bool needs_save = false;

    for (const auto &communication : communications)
    {
        auto device = power_strip_models::create(communication, m_registry.persist());
        if (!device)
        {
            SPDLOG_LOGGER_ERROR(SOKKETTER_LOGGER, "Failed creating the device!");
            continue;
        }

        /**
         * @brief look for saved configuration of this device.
         */
        auto it = std::find_if(database_snapshot.begin(), database_snapshot.end(),
            [&](const std::shared_ptr<power_strip_base> &item) {
                return item->id() == device->id();
            });

        if (it == database_snapshot.end())
        {
            /**
             * @brief a first-time device: hand it to the caller, which integrates it under the
             * database mutex and persists it at most once per run.
             */
            SPDLOG_LOGGER_DEBUG(
                SOKKETTER_LOGGER, "{}: new device was successfully created!", device->to_string());

            /**
             * @brief the device answered during this run, so it is handled: the detach sweep
             * must not disconnect the freshly added device.
             */
            handled_ids.insert(device->id());

            new_devices.push_back(std::move(device));
            continue;
        }

        /**
         * @brief the device already answered at its last known address and was reattached there,
         * the communication found by the search is skipped.
         */
        if (handled_ids.count(device->id()) != 0)
        {
            continue;
        }

        const auto saved_address = (*it)->address();

        (*it)->initialize(communication);

        /**
         * @brief the stored device answered through this search, so it is handled for the
         * detach sweep of the run.
         */
        handled_ids.insert(device->id());

        /**
         * @brief the device was found at a different address than the last known one, the caller
         * persists the new address as the new last known address.
         */
        if ((*it)->address() != saved_address)
        {
            needs_save = true;

            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: device moved to a new address '{}', the last known address is updated.",
                (*it)->to_string(), (*it)->address());
        }
    }

    return needs_save;
}

auto device_enumerator::probe_last_known_addresses(const device_registry::strips &database,
    const sokketter::device_filter &filter, std::set<std::string> &handled_ids) -> bool
{
    const auto probes = power_strip_models::last_address_probes(database, filter);
    if (probes.empty())
    {
        return false;
    }

    SPDLOG_LOGGER_DEBUG(
        SOKKETTER_LOGGER, "Probing {} last known address(es) of stored devices.", probes.size());

    std::vector<kommpot::device_identification> identifications;
    identifications.reserve(probes.size());
    for (const auto &probe : probes)
    {
        identifications.push_back(probe.identification);
    }

    const auto communications = m_search.find(identifications);

    bool needs_save = false;
    /**
     * @brief identities of stored devices whose last known address was answered by a host with
     * an unexpected identity and is already reported.
     */
    std::set<std::string> taken_over_ids;

    for (const auto &communication : communications)
    {
        if (communication == nullptr)
        {
            continue;
        }

        const auto identification_variant = communication->identification();
        const auto *identification =
            std::get_if<kommpot::http_device_identification>(&identification_variant);
        if (identification == nullptr)
        {
            continue;
        }

        /**
         * @brief the host that answered is associated with a stored probe by identity (MAC)
         * rather than by the probed address: kommpot normalizes addresses, so the answering
         * address may differ in form from the stored one, and the device may have moved to an
         * address that belongs to another stored device's probe.
         */
        auto it = std::find_if(
            probes.begin(), probes.end(), [&](const power_strip_models::last_address_probe &probe) {
                return probe.device && probe.device->id() == identification->mac;
            });
        if (it == probes.end())
        {
            /**
             * @brief a host with an unexpected identity answers at a probed address, so that
             * address has been taken over; the stored device is not reattached here and has to
             * be searched for again by the regular search.
             */
            auto taken_it = std::find_if(probes.begin(), probes.end(),
                [&](const power_strip_models::last_address_probe &probe) {
                    return probe.identification.address == identification->address;
                });
            if (taken_it != probes.end() && taken_it->device != nullptr)
            {
                SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                    "{}: the host at the last known address '{}' has an unexpected identity '{}', "
                    "searching for the device again.",
                    taken_it->device->to_string(), identification->address, identification->mac);
                taken_over_ids.insert(taken_it->device->id());
            }
            else
            {
                SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
                    "a host with the unexpected identity '{}' answered at the probed address "
                    "'{}', searching for the stored devices again.",
                    identification->mac, identification->address);
            }
            continue;
        }

        const auto &device = it->device;

        const auto saved_address = device->address();
        if (!device->initialize(communication))
        {
            SPDLOG_LOGGER_ERROR(
                SOKKETTER_LOGGER, "{}: failed reattaching the communication!", device->to_string());
            continue;
        }

        handled_ids.insert(device->id());

        /**
         * @brief initialize() adopts the address the host answered at, which kommpot may report
         * in a normalized form or which may be a new address the device moved to; persist the
         * changed last known address.
         */
        if (device->address() != saved_address)
        {
            needs_save = true;

            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: the last known address was updated from '{}' to '{}'.", device->to_string(),
                saved_address, device->address());
        }
        else
        {
            SPDLOG_LOGGER_DEBUG(SOKKETTER_LOGGER,
                "{}: device answered at its last known address '{}'.", device->to_string(),
                identification->address);
        }
    }

    /**
     * @brief stored devices that were not reattached during the probe are searched for by the
     * regular search that follows it.
     */
    for (const auto &probe : probes)
    {
        if (probe.device == nullptr)
        {
            continue;
        }

        const auto id = probe.device->id();
        if (handled_ids.count(id) != 0 || taken_over_ids.count(id) != 0)
        {
            continue;
        }

        SPDLOG_LOGGER_WARN(SOKKETTER_LOGGER,
            "{}: device did not answer at its last known address '{}', searching for the device "
            "again.",
            probe.device->to_string(), probe.identification.address);
    }

    return needs_save;
}

auto device_enumerator::new_status_received(
    kommpot::enumeration_status status, const sokketter::status_callback &status_cb) -> void
{
    if (status_cb == nullptr)
    {
        return;
    }

    switch (status)
    {
    case kommpot::enumeration_status::ENUMERATING_USB_DEVICES: {
        status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_USB_DEVICES);
        break;
    }
    case kommpot::enumeration_status::ENUMERATING_ETHERNET_DEVICES: {
        status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        break;
    }
    case kommpot::enumeration_status::ENUMERATING_HTTP_DEVICES: {
        status_cb(sokketter::enumeration_status::LOOKING_FOR_NEW_ETHERNET_DEVICES);
        break;
    }
    case kommpot::enumeration_status::COMPLETED: {
        status_cb(sokketter::enumeration_status::COMPLETED);
        break;
    }
    case kommpot::enumeration_status::UNKNOWN:
    default: {
        break;
    }
    }
}
