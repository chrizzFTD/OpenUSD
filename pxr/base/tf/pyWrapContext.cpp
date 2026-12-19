//
// Copyright 2016 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//

#include "pxr/pxr.h"

#include "pxr/base/tf/pyWrapContext.h"
#include "pxr/base/tf/diagnosticLite.h"
#include "pxr/base/tf/instantiateSingleton.h"

#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

TF_INSTANTIATE_SINGLETON(Tf_PyWrapContextManager);

// The calling thread's stack of context names.
static thread_local std::vector<std::string> _contextStack;

Tf_PyWrapContextManager::Tf_PyWrapContextManager() = default;

std::string
Tf_PyWrapContextManager::GetCurrentContext() const
{
    return _contextStack.empty() ? std::string() : _contextStack.back();
}

void
Tf_PyWrapContextManager::PushContext(std::string const &ctx)
{
    _contextStack.push_back(ctx);
}

void
Tf_PyWrapContextManager::PopContext()
{
    _contextStack.pop_back();
}

PXR_NAMESPACE_CLOSE_SCOPE
