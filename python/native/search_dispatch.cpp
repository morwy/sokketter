#include "search_dispatch.h"

#include <pybind11/stl.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace py = pybind11;

namespace {
    /**
     * @brief the dispatcher; allocated once and never destroyed, so that no Python object is
     * released during or after interpreter finalization.
     */
    py::object *g_dispatcher = nullptr;

    /**
     * @brief guards the count of callbacks in the dispatch and the open flag.
     */
    std::mutex g_mutex;

    /**
     * @brief wakes close_search_dispatch() when the last callback left the dispatch.
     */
    std::condition_variable g_idle;

    /**
     * @brief callbacks that entered the dispatch and have not left it.
     */
    std::size_t g_callbacks_inside = 0;

    /**
     * @brief whether callbacks still reach the dispatcher.
     */
    bool g_is_open = false;

    /**
     * @brief callbacks of the calling thread that are inside the dispatch: a fake-mode search
     * delivers on the thread that started it, which may be the one that closes the dispatch.
     */
    thread_local std::size_t t_callbacks_inside = 0;

    /**
     * @brief counts one callback inside the dispatch for its lifetime, if the dispatch is open.
     */
    class dispatch_entry
    {
    public:
        dispatch_entry()
        {
            const std::lock_guard<std::mutex> lock(g_mutex);
            m_is_admitted = g_is_open;
            if (m_is_admitted)
            {
                ++g_callbacks_inside;
                ++t_callbacks_inside;
            }
        }

        ~dispatch_entry()
        {
            if (!m_is_admitted)
            {
                return;
            }

            const std::lock_guard<std::mutex> lock(g_mutex);
            --g_callbacks_inside;
            --t_callbacks_inside;
            g_idle.notify_all();
        }

        dispatch_entry(const dispatch_entry &) = delete;
        auto operator=(const dispatch_entry &) -> dispatch_entry & = delete;

        /**
         * @brief whether the callback may call the dispatcher.
         */
        [[nodiscard]] auto is_admitted() const -> bool
        {
            return m_is_admitted;
        }

    private:
        bool m_is_admitted = false;
    };

    /**
     * @brief hands one search callback to the dispatcher; never throws into the library.
     * @param token the search the callback belongs to.
     * @param kind what the payload is.
     * @param make_payload builds the payload; called with the GIL held.
     */
    template <typename MakePayload>
    auto dispatch(std::uint64_t token, sokketter_python::search_event_kind kind,
        MakePayload &&make_payload) noexcept -> void
    {
        const dispatch_entry entry;
        if (!entry.is_admitted())
        {
            return;
        }

        const py::gil_scoped_acquire gil;
        try
        {
            (*g_dispatcher)(token, static_cast<int>(kind), make_payload());
        }
        catch (py::error_already_set &error)
        {
            error.discard_as_unraisable("sokketter search callback");
        }
        catch (const std::exception &error)
        {
            PyErr_SetString(PyExc_RuntimeError, error.what());
            PyErr_WriteUnraisable(nullptr);
        }
        catch (...)
        {
            PyErr_SetString(PyExc_RuntimeError, "unknown C++ exception in a search callback");
            PyErr_WriteUnraisable(nullptr);
        }
    }
} // namespace

auto sokketter_python::set_search_dispatcher(const py::object &dispatcher) -> void
{
    if (g_dispatcher != nullptr)
    {
        throw std::runtime_error("the search dispatcher is already set");
    }

    g_dispatcher = new py::object(dispatcher);

    const std::lock_guard<std::mutex> lock(g_mutex);
    g_is_open = true;
}

auto sokketter_python::start_device_search_with_token(
    const sokketter::device_filter &filter, std::uint64_t token) -> void
{
    sokketter::start_device_search(
        filter,
        [token](std::vector<std::shared_ptr<sokketter::power_strip>> &devices) {
            dispatch(token, search_event_kind::DEVICES, [&devices]() {
                py::object list = py::cast(devices);
                if (!list)
                {
                    throw py::error_already_set();
                }
                return list;
            });
        },
        [token](sokketter::enumeration_status status) {
            dispatch(token, search_event_kind::STATUS, [status]() { return py::cast(status); });
        });
}

auto sokketter_python::close_search_dispatch(double timeout_seconds) -> bool
{
    std::unique_lock<std::mutex> lock(g_mutex);
    g_is_open = false;

    /**
     * @attention waits only for other threads' callbacks: one of this thread's own would never
     * leave while this thread waits.
     */
    const std::size_t own_callbacks = t_callbacks_inside;
    return g_idle.wait_for(lock, std::chrono::duration<double>(timeout_seconds),
        [own_callbacks]() { return g_callbacks_inside == own_callbacks; });
}
