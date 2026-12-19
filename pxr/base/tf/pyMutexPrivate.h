//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_BASE_TF_PY_MUTEX_PRIVATE_H
#define PXR_BASE_TF_PY_MUTEX_PRIVATE_H

#include "pxr/pxr.h"

#include "pxr/base/tf/pySafePython.h"

PXR_NAMESPACE_OPEN_SCOPE

// A mutex for C++ state that is only accessed while holding a TfPyLock, such
// as registries that Python bindings read and write.
//
// With the GIL, holding a TfPyLock already serializes that access, so this
// does nothing.  Free-threaded Python (Py_GIL_DISABLED) gives no such
// guarantee, so this is a PyMutex.  A thread waiting for a PyMutex detaches
// from the interpreter, so it cannot keep the interpreter from stopping the
// world (for example, to collect garbage) while another thread holds it.
//
// Lock it only while attached to the interpreter (holding a TfPyLock), and
// don't call code that can run Python code or allocate Python objects while
// holding it: that may need the interpreter to stop the world, or it may lock
// the same mutex again.  It is not recursive.
class Tf_PyMutex
{
public:
    Tf_PyMutex() = default;
    Tf_PyMutex(Tf_PyMutex const &) = delete;
    Tf_PyMutex &operator=(Tf_PyMutex const &) = delete;

#ifdef Py_GIL_DISABLED
    void lock() { PyMutex_Lock(&_mutex); }
    void unlock() { PyMutex_Unlock(&_mutex); }

private:
    PyMutex _mutex = {0};
#else
    void lock() {}
    void unlock() {}
#endif
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif // PXR_BASE_TF_PY_MUTEX_PRIVATE_H
