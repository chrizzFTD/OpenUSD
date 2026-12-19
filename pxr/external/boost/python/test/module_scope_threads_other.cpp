//
// Copyright 2026 Pixar
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
// Test that modules initialized on different threads at once define their
// contents in their own scope.  See module_scope_threads.py.

#include "pxr/external/boost/python/module.hpp"
#include "pxr/external/boost/python/def.hpp"
#include "pxr/external/boost/python/import.hpp"

static int get_value() { return 1; }

PXR_BOOST_PYTHON_MODULE(module_scope_threads_other_ext,
                        PXR_BOOST_NAMESPACE::python::mod_gil_not_used())
{
    using namespace PXR_BOOST_NAMESPACE::python;
    def("defined_before_wait", get_value);
    // Wait until the other module's initialization is in progress too, and
    // don't finish before the other module defined its contents.
    object sync = import("module_scope_threads_sync");
    sync.attr("wait")();
    def("defined_after_wait", get_value);
    sync.attr("wait")();
}
