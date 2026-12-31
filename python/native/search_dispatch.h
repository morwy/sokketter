#ifndef SOKKETTER_PYTHON_SEARCH_DISPATCH_H
#define SOKKETTER_PYTHON_SEARCH_DISPATCH_H

#pragma once

#include <libsokketter.h>

#include <pybind11/pybind11.h>

#include <cstdint>

namespace sokketter_python {
    /**
     * @brief what a search callback delivers to the dispatcher.
     */
    enum class search_event_kind : int
    {
        DEVICES = 0,
        STATUS = 1
    };

    /**
     * @brief sets the Python callable that receives every search callback as
     * dispatcher(token, kind, payload) and opens the dispatch.
     *
     * The payload is a list of PowerStrip objects (DEVICES) or an EnumerationStatus (STATUS). The
     * dispatcher must not raise; if it does, the error is reported as unraisable and the library
     * never sees it. Called once, by the sokketter package, with the GIL held.
     *
     * @param dispatcher the callable; it is kept alive until the process ends.
     */
    auto set_search_dispatcher(const pybind11::object &dispatcher) -> void;

    /**
     * @brief starts a library device search whose callbacks reach the dispatcher with this token.
     *
     * The callbacks handed to the library capture only the token, so no Python object is ever
     * owned, copied or destroyed by a library thread. Called without the GIL.
     *
     * @param filter the buses to search.
     * @param token tells the dispatcher which Python callbacks belong to this search.
     */
    auto start_device_search_with_token(
        const sokketter::device_filter &filter, std::uint64_t token) -> void;

    /**
     * @brief closes the dispatch for good: later callbacks are dropped, and the call returns once
     * no callback is in the dispatcher any more, or when the timeout ran out. Called without the
     * GIL.
     * @param timeout_seconds how long to wait for callbacks in the dispatcher.
     * @return false if callbacks were still in the dispatcher when the timeout ran out.
     */
    auto close_search_dispatch(double timeout_seconds) -> bool;
} // namespace sokketter_python

#endif // SOKKETTER_PYTHON_SEARCH_DISPATCH_H
