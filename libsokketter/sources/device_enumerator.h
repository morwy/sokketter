#ifndef DEVICE_ENUMERATOR_H
#define DEVICE_ENUMERATOR_H

#pragma once

#include <device_registry.h>
#include <device_search.h>
#include <libsokketter.h>
#include <third-party/kommpot/libkommpot/include/libkommpot.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

/**
 * @brief runs device searches one at a time.
 * @attention callbacks arrive on the search thread or on kommpot's thread, never under a lock. It
 * must outlive device_search::stop(), because an abandoned search may still report.
 */
class device_enumerator
{
public:
    /**
     * @brief creates an enumerator; no search runs until run() or start() is called.
     * @param search finds the devices; must outlive the enumerator.
     * @param registry receives the found strips; must outlive the enumerator.
     * @param completion_timeout upper bound on the time the search thread waits for the
     * asynchronous kommpot search of a run to report completion. Acts only as a last-resort
     * safety net, so that an enumeration that never reports completion cannot wedge all later
     * enumerations.
     */
    device_enumerator(device_search &search, device_registry &registry,
        std::chrono::milliseconds completion_timeout = std::chrono::minutes(5));

    /**
     * @brief stops the enumerator: see stop().
     */
    ~device_enumerator();

    /**
     * @brief not copyable: the enumerator owns its search thread.
     */
    device_enumerator(const device_enumerator &) = delete;

    /**
     * @brief not copyable: the enumerator owns its search thread.
     */
    auto operator=(const device_enumerator &) -> device_enumerator & = delete;

    /**
     * @brief blocking enumeration: probes last known addresses, runs a full kommpot search and
     * integrates the results into the database, exactly like the asynchronous path but executed
     * on the caller's thread. The database mutex is never held across blocking network or device
     * I/O; the probe and the device creation/reattachment run against snapshots and the database
     * mutations take the mutex only briefly.
     * @param filter the buses to search; stored strips of the other buses are detached.
     * @return the whole database sorted by name, as a copy of the device pointers that stays
     * valid independently of any concurrent enumeration.
     * @attention waits for a running search first: only one search runs at a time. Called from a
     * search callback, it returns the known strips without searching, as waiting for the search
     * that runs the callback would never end.
     */
    auto run(const sokketter::device_filter &filter = {})
        -> std::vector<std::shared_ptr<sokketter::power_strip>>;

    /**
     * @brief searches on the search thread; the latest request waiting behind a running search,
     * blocking or not, wins.
     * @param filter the buses to search; stored strips of the other buses are detached.
     * @param device_cb receives the whole list of known strips each time it changed.
     * @param status_cb receives the progress of the search, ending with COMPLETED.
     */
    auto start(const sokketter::device_filter &filter, sokketter::device_callback device_cb,
        sokketter::status_callback status_cb) -> void;

    /**
     * @brief stops for good: drops a waiting request, ends the wait for kommpot, joins the search
     * thread, then waits for a running run() and for callbacks still running on kommpot's thread.
     * Afterwards start() and run() search nothing until resume() is called, and callbacks that
     * kommpot still delivers are dropped.
     * @attention must not be called from a search callback, which stop() would wait for.
     */
    auto stop() -> void;

    /**
     * @brief lets start() and run() search again after stop().
     * @attention only once the device search is started again, so that no search reaches a
     * search layer that is torn down.
     */
    auto resume() -> void;

private:
    /**
     * @brief finds the devices.
     */
    device_search &m_search;

    /**
     * @brief receives the found strips.
     */
    device_registry &m_registry;

    /**
     * @brief upper bound on waiting for an asynchronous search to report completion.
     */
    const std::chrono::milliseconds m_completion_timeout;

    /**
     * @brief a single device enumeration request: the filter plus the callbacks bound to the run
     * itself, so that a new request can never overwrite (or race with) the callbacks of a run
     * that is still delivering results.
     */
    struct enumeration_request
    {
        /**
         * @brief the buses to search.
         */
        sokketter::device_filter filter;

        /**
         * @brief receives the whole list of known strips each time it changed.
         */
        sokketter::device_callback device_cb;

        /**
         * @brief receives the progress of the search.
         */
        sokketter::status_callback status_cb;
    };

    /**
     * @brief guards m_search_thread while it is started or joined.
     */
    std::mutex m_search_thread_mutex;

    /**
     * @brief worker thread running the blocking device enumeration (last known address probe and
     * the kommpot search), so that the calling thread (e.g. the Qt GUI thread) returns
     * immediately.
     *
     * The search thread stays alive for the whole enumeration: once the asynchronous kommpot
     * search is scheduled, it blocks until kommpot reports completion, therefore
     * m_search_running accurately means that an enumeration is running from start to finish, and
     * is cleared only when the search thread has finished its last enumeration.
     */
    std::thread m_search_thread;

    /**
     * @brief true from the start of an enumeration on the search thread until the search thread
     * has finished its last enumeration.
     */
    std::atomic_bool m_search_running = false;

    /**
     * @brief debounce slot for a request that arrived while an enumeration was already running.
     * The latest request wins and is executed exactly once when the running enumeration
     * completes, so that a refresh request is never silently swallowed. Guarded by
     * m_enumeration_pending_mutex, which the search thread also acquires between enumerations to
     * consume a pending request; both clearing m_search_running and queueing a request hold this
     * mutex, so that a request arriving right at the end of an enumeration cannot be lost.
     */
    bool m_has_pending_request = false;

    /**
     * @brief the request waiting behind the running enumeration; valid while
     * m_has_pending_request is set.
     */
    std::shared_ptr<const enumeration_request> m_pending_request;

    /**
     * @brief guards the pending request, the end of an enumeration and m_blocking_run.
     */
    std::mutex m_enumeration_pending_mutex;

    /**
     * @brief true while run() searches; guarded by m_enumeration_pending_mutex.
     */
    bool m_blocking_run = false;

    /**
     * @brief signalled whenever a search or a callback ends, so that a waiting run() can start
     * and stop() can return.
     */
    std::condition_variable m_search_idle_cv;

    /**
     * @brief set by stop(), cleared by resume(); guarded by m_enumeration_pending_mutex.
     */
    bool m_is_stopped = false;

    /**
     * @brief the callbacks running on kommpot's thread; guarded by m_enumeration_pending_mutex.
     */
    int m_active_callbacks = 0;

    /**
     * @brief guards the generations and the wait on m_enumeration_completion_cv.
     */
    std::mutex m_enumeration_completion_mutex;

    /**
     * @brief completion signal of the asynchronous kommpot search of the current enumeration run.
     * The search thread blocks on m_enumeration_completion_cv until the current run's status
     * callback reports COMPLETED, so that it cannot finish (and clear m_search_running) while
     * kommpot is still enumerating.
     *
     * Completions are tagged with a generation: every run claims a new m_enumeration_generation
     * before scheduling its kommpot search, and that search's COMPLETED callback records the
     * generation into m_completed_generation. A late completion from a run whose wait was
     * abandoned (by the timeout or a shutdown abort) is therefore inert: it cannot make a later
     * run believe its own enumeration finished when that later run's kommpot search was rejected
     * by kommpot's overlapping-enumeration guard and never reports completion of its own.
     */
    std::condition_variable m_enumeration_completion_cv;

    /**
     * @brief the generation the current run claimed.
     */
    uint64_t m_enumeration_generation = 0;

    /**
     * @brief the generation of the latest run whose search reported COMPLETED.
     * @attention kommpot runs one search at a time and ignores a new one meanwhile, so a search
     * of kommpot is still running while this is behind m_enumeration_generation.
     */
    uint64_t m_completed_generation = 0;

    /**
     * @brief the generation whose completion the search thread waits for; 0 while it waits for
     * none. Found devices of any other generation belong to an abandoned search and are dropped.
     */
    uint64_t m_waiting_generation = 0;

    /**
     * @brief set by stop() to make the search thread give up waiting for a kommpot
     * completion that would never arrive, so that joining it during shutdown cannot hang.
     */
    std::atomic_bool m_search_thread_abort = false;

    /**
     * @brief the blocking search of run(), once no other search runs.
     * @param filter the buses to search.
     * @return the whole database sorted by name, without the strips the filter leaves out.
     */
    auto run_blocking(const sokketter::device_filter &filter)
        -> std::vector<std::shared_ptr<sokketter::power_strip>>;

    /**
     * @brief counts a callback on kommpot's thread for as long as it lives; see enter_callback().
     */
    class callback_scope
    {
    public:
        /**
         * @brief enters the callback.
         * @param enumerator the enumerator the callback belongs to.
         */
        explicit callback_scope(device_enumerator &enumerator);

        /**
         * @brief leaves the callback, if it was entered.
         */
        ~callback_scope();

        /**
         * @brief not copyable: the callback is left once.
         */
        callback_scope(const callback_scope &) = delete;

        /**
         * @brief not copyable: the callback is left once.
         */
        auto operator=(const callback_scope &) -> callback_scope & = delete;

    private:
        /**
         * @brief the enumerator the callback belongs to.
         */
        device_enumerator &m_enumerator;

    public:
        /**
         * @brief whether the callback may run; false once the enumerator is stopped.
         */
        const bool entered;
    };

    /**
     * @brief counts a callback on kommpot's thread as running, unless the enumerator is stopped.
     * @return true if the callback may run; it must then call leave_callback() when it ends.
     */
    auto enter_callback() -> bool;

    /**
     * @brief ends a callback counted by enter_callback().
     */
    auto leave_callback() -> void;

    /**
     * @brief waits until kommpot finished the searches of earlier runs, as it ignores a new one
     * while one is running.
     * @return true if none is running; false if one still runs after the completion timeout, or
     * stop() was called.
     */
    auto wait_for_earlier_searches() -> bool;

    /**
     * @brief ends the blocking search of run(), and starts a background search that was requested
     * meanwhile.
     */
    auto finish_blocking_run() -> void;

    /**
     * @brief starts the search thread for a request.
     * @param request the first request the thread runs; it then runs the pending ones.
     * @attention the caller holds m_search_thread_mutex and has set m_search_running.
     */
    auto launch_search_thread_locked(const std::shared_ptr<const enumeration_request> &request)
        -> void;

    /**
     * @brief runs one full enumeration synchronously on the search thread: the blocking USB
     * enumeration, the last known address probe, and the asynchronous kommpot ethernet search,
     * whose completion is waited for, so that this function returns only when the whole
     * enumeration is really over.
     *
     * @param request the request (filter plus run callbacks) to execute. Held by shared pointer,
     * so that the run context outlives the kommpot callbacks even when the search thread returns
     * early during a shutdown abort.
     */
    auto run_enumeration(const std::shared_ptr<const enumeration_request> &request) -> void;

    /**
     * @brief probes the last known addresses of the stored network devices before the regular
     * network search.
     *
     * Every communication that answers is associated with a stored device by identity (MAC), so a
     * device is only re-attached when its MAC address still matches. A host with a foreign
     * identity at a probed address is ignored here; the regular search picks it up if it is a
     * supported device, while the stored device itself is searched for again. A stored device that
     * answers at an address different from its stored one (moved device or kommpot address
     * normalization) adopts the new address.
     *
     * @param database snapshot of the stored devices to build the probes from.
     * @param filter stating which device types are being enumerated.
     * @param handled_ids receives the identities re-attached during the probe.
     * @return true when the database must be saved (a device adopted a new address), false
     * otherwise.
     * @attention the probe does not structurally modify the database: it works on a snapshot
     * of the registry.
     */
    auto probe_last_known_addresses(const device_registry::strips &database,
        const sokketter::device_filter &filter, std::set<std::string> &handled_ids) -> bool;

    /**
     * @brief turns the communications reported by an enumeration into devices without touching
     * the structure of the database: a fresh device is created through the factory (which opens
     * the communication and performs the device I/O), a communication of a device that was
     * already reattached at its last known address during this enumeration run is skipped, and
     * the communication of an already stored device reattaches that stored device (adopting the
     * new last known address when it moved). The devices that were not stored before are
     * collected in new_devices for the caller to hand to the registry.
     *
     * @param communications the communications found by the enumeration.
     * @param handled_ids in/out: the identities re-attached via their last known address during
     * this enumeration run; the identities of the stored devices reattached here are added, so
     * that a later detach sweep knows the device answered in this run.
     * @param new_devices receives the freshly created devices that are not yet in the database.
     * @return true when a reattached stored device adopted a new address, meaning the database
     * must be saved, false otherwise.
     * @attention performs blocking device I/O on a snapshot of the registry; each device object
     * serializes access to its own mutable state through its state mutex.
     */
    auto create_and_reattach(
        const std::vector<std::shared_ptr<kommpot::device_communication>> &communications,
        std::set<std::string> &handled_ids, device_registry::strips &new_devices) -> bool;

    /**
     * @brief processes the communications reported by an enumeration.
     *
     * @param communications the communications found by the enumeration.
     * @param handled_ids in/out: the identities re-attached via their last known address during
     * this enumeration run; the identities of the stored devices reattached through
     * create_and_reattach are added, so that the detach sweep below does not disconnect a device
     * that answered in this run.
     * @param searched the buses this enumeration searched; used by the detach sweep
     * to disconnect the stored devices of these types that did not answer.
     * @param device_cb the callback bound to the enumeration run that received the
     * communications, notified with the updated database.
     */
    auto new_devices_received(
        std::vector<std::shared_ptr<kommpot::device_communication>> communications,
        std::set<std::string> &handled_ids, const sokketter::device_filter &searched,
        const sokketter::device_callback &device_cb) -> void;

    /**
     * @brief processes a status reported by an enumeration.
     *
     * @param status the status reported by kommpot.
     * @param status_cb the callback bound to the enumeration run the status belongs to.
     */
    auto new_status_received(
        kommpot::enumeration_status status, const sokketter::status_callback &status_cb) -> void;
};

#endif // DEVICE_ENUMERATOR_H
