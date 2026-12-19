//
// Copyright 2016 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_BASE_TF_PY_WRAP_CONTEXT_H
#define PXR_BASE_TF_PY_WRAP_CONTEXT_H

#include "pxr/pxr.h"

#include "pxr/base/tf/singleton.h"

#include <string>

PXR_NAMESPACE_OPEN_SCOPE

// This is used internally by the Tf python wrapping infrastructure.
//
// The context is the module that the calling thread is wrapping.  Threads can
// import (and so wrap) modules concurrently, so each thread has its own.

class Tf_PyWrapContextManager {
    Tf_PyWrapContextManager(const Tf_PyWrapContextManager&) = delete;
    Tf_PyWrapContextManager&
    operator=(const Tf_PyWrapContextManager&) = delete;

  public:

    typedef Tf_PyWrapContextManager This;
    
    static This &GetInstance() {
        return TfSingleton<This>::GetInstance();
    }

    std::string GetCurrentContext() const;

    void PushContext(std::string const &ctx);

    void PopContext();

  private:

    Tf_PyWrapContextManager();

    friend class TfSingleton<This>;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif // PXR_BASE_TF_PY_WRAP_CONTEXT_H
