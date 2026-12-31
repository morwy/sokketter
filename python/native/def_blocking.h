#ifndef SOKKETTER_PYTHON_DEF_BLOCKING_H
#define SOKKETTER_PYTHON_DEF_BLOCKING_H

#pragma once

#include <pybind11/pybind11.h>

#include <utility>

namespace sokketter_python {
    /**
     * @brief binds a function that may block, so that it never holds the GIL while it runs.
     *
     * Every library call that may wait (device I/O, a device search, file access, initialize and
     * deinitialize) must be bound with this, not with def(): a search callback or a logging thread
     * needs the GIL while such a call waits for it.
     *
     * @param scope the module or class to add the function to.
     * @param name the Python name of the function.
     * @param function the function; its arguments are converted before and its result after the
     * GIL is released.
     * @param extra further pybind11 attributes, e.g. py::arg or a docstring.
     * @return the scope, for chaining.
     */
    template <typename Scope, typename Function, typename... Extra>
    auto def_blocking(Scope &scope, const char *name, Function &&function, const Extra &...extra)
        -> Scope &
    {
        return scope.def(name, std::forward<Function>(function),
            pybind11::call_guard<pybind11::gil_scoped_release>(), extra...);
    }
} // namespace sokketter_python

#endif // SOKKETTER_PYTHON_DEF_BLOCKING_H
