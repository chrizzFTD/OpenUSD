//
// Copyright 2016 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "pxr/base/tf/pySafePython.h"

#include "pxr/pxr.h"
#include "pxr/base/tf/hash.h"
#include "pxr/base/tf/mallocTag.h"
#include "pxr/base/tf/pyIdentity.h"
#include "pxr/base/tf/pyMutexPrivate.h"
#include "pxr/base/tf/pyUtils.h"
#include "pxr/base/tf/staticData.h"
#include "pxr/base/tf/stackTrace.h"

#include <mutex>
#include <vector>

// Compile-time option to help debug identity issues.
//#define DEBUG_IDENTITY

using std::string;
using std::vector;

PXR_NAMESPACE_OPEN_SCOPE

Tf_PyOwnershipPtrMap::_CacheType Tf_PyOwnershipPtrMap::_cache;

namespace {

// The states from PyGILState_Ensure for this thread's nested _LockPython
// calls; see _LockPython below.
thread_local vector<PyGILState_STATE> _pyLockStates;

// References that _DeferredDecRefs could not drop while this thread was in
// _LockPython; _UnlockPython drops them.
thread_local vector<PyObject *> _pendingDecRefs;

// Python references to drop once the lock is released.  Dropping a reference
// can run arbitrary code, including C++ destructors that take other locks, so
// if this thread is in _LockPython, they are dropped when it leaves instead.
class _DeferredDecRefs {
public:
    _DeferredDecRefs() = default;
    _DeferredDecRefs(_DeferredDecRefs const &) = delete;
    _DeferredDecRefs &operator=(_DeferredDecRefs const &) = delete;
    ~_DeferredDecRefs() {
        if (!_pyLockStates.empty()) {
            _pendingDecRefs.insert(
                _pendingDecRefs.end(), _objs.begin(), _objs.end());
            return;
        }
        for (PyObject *obj: _objs) {
            Py_XDECREF(obj);
        }
    }
    void Add(PyObject *obj) {
        if (obj) {
            _objs.push_back(obj);
        }
    }
private:
    vector<PyObject *> _objs;
};

} // anon

// A Python identity: a weak reference to the Python object, plus a strong
// reference while C++ code holds the object (see Tf_PyOwnershipPtrMap).
// Accessed only while holding _GetIdentityMapMutex().
struct Tf_PyIdHandle {
    // Return a new reference to the referent, or null if it has expired.
    PyObject *GetRef() const {
        if (!weakRef) {
            return nullptr;
        }
        PyObject *obj;
        if (Tf_PyWeakrefGetRef(weakRef, &obj) < 0) {
            // CODE_COVERAGE_OFF weakRef always comes from PyWeakref_NewRef,
            // so this can only happen if there's a bug.  Note that obj is
            // unspecified on this path and must not be read.
            PyErr_Clear();
            return nullptr;
            // CODE_COVERAGE_ON
        }
        return obj;
    }

    // Hand the references held by this handle to \p decRefs.
    void Clear(_DeferredDecRefs *decRefs) {
        decRefs->Add(weakRef);
        decRefs->Add(acquired);
        weakRef = acquired = nullptr;
    }

    PyObject *weakRef = nullptr;
    // The reference acquired by Tf_PyIdentityHelper::Acquire, or null when
    // not acquired.
    PyObject *acquired = nullptr;
};

typedef TfHashMap<void const *, Tf_PyIdHandle, TfHash> _IdentityMap;

static _IdentityMap& _GetIdentityMap()
{
    static _IdentityMap* _identityMap = new _IdentityMap();
    return *_identityMap;
}

static Tf_PyMutex &_GetIdentityMapMutex()
{
    static Tf_PyMutex *mutex = new Tf_PyMutex();
    return *mutex;
}

static void _WeakBaseDied(void const *key) {
    // Python may be already shut down (like in exit()).  If so, do nothing.
    if (!Py_IsInitialized()) {
        return;
    }    
    // Erase python identity.
    Tf_PyIdentityHelper::Erase(key);
};

static std::string _GetTypeName(PyObject *obj) {
    using namespace pxr_boost::python;
    TfPyLock lock;
    handle<> typeHandle( borrowed<>( PyObject_Type(obj) ) );
    if (typeHandle) {
        object classObj(typeHandle);
        object nameObj(classObj.attr("__name__"));
        extract<string> name(nameObj);
        if (name.check())
            return name();
    }
    return "unknown";
}


#ifdef DEBUG_IDENTITY

#include <map>
#include <utility>
using std::map;
using std::make_pair;

TfStaticData<map<void const *, string> > _establishedIdentityStacks;

static void _RecordEstablishedIdentityStack(void const *key)
{
    _establishedIdentityStacks->insert(make_pair(key, TfGetStackTrace()));
}

static void _EraseEstablishedIdentityStack(void const *key)
{
    _establishedIdentityStacks->erase(key);
}

static void _IssueMultipleIdentityErrorStacks(void const *key)
{
    fprintf(stderr, "****** Original identity for %p established here:\n", key);
    fprintf(stderr, "%s\n",
            _establishedIdentityStacks->find(key)->second.c_str());
    fprintf(stderr, "****** Currently:\n");
    fprintf(stderr, "%s\n", TfGetStackTrace().c_str());
}

#else

static void _RecordEstablishedIdentityStack(void const *)
{
}

static void _EraseEstablishedIdentityStack(void const *)
{
}

static void _IssueMultipleIdentityErrorStacks(void const *)
{
}

#endif


// With the GIL, an identity that has expired while acquired, or that is
// acquired or released twice in a row, can only come from a bug.  Free-threaded
// Python can destroy the Python object of an identity while another thread
// takes a new reference to its C++ object, which acquires the identity: then
// these states are expected, and the next identity set for the object replaces
// the expired one.
#ifdef Py_GIL_DISABLED
static constexpr bool _identityRacesExpected = true;
#else
static constexpr bool _identityRacesExpected = false;
#endif

// Make \p obj the identity of \p key and return null, unless \p key already
// has an identity.  Then return a new reference to it, or null if it has
// expired, and set \p *existed.  An existing identity stays in place if it is
// \p obj, or if it has not expired and \p keepLive is true; otherwise \p obj
// replaces it.  The caller must hold a TfPyLock.
static PyObject *
_SetIdentity(void const *key, PyObject *obj, bool keepLive, bool *existed,
             _DeferredDecRefs *decRefs)
{
    static std::once_flag once;
    std::call_once(once, [](){
        Tf_ExpiryNotifier::SetNotifier(_WeakBaseDied);
    });

    // Make the new identity before taking the lock, since this allocates.
    Tf_PyIdHandle handle;
    handle.weakRef = PyWeakref_NewRef(obj, 0);
    if (!handle.weakRef) {
        // CODE_COVERAGE_OFF Can only happen if obj does not support weak
        // references, which would be a bug.
        PyErr_Clear();
        TF_CODING_ERROR("Could not make a weak reference to the Python "
                        "identity of C++ object %p", key);
        *existed = false;
        return nullptr;
        // CODE_COVERAGE_ON
    }
    Py_INCREF(obj);
    handle.acquired = obj;

    std::lock_guard<Tf_PyMutex> guard(_GetIdentityMapMutex());
    auto result = _GetIdentityMap().insert({key, handle});
    *existed = !result.second;
    if (result.second) {
        _RecordEstablishedIdentityStack(key);
        return nullptr;
    }
    Tf_PyIdHandle &existing = result.first->second;
    PyObject *existingObj = existing.GetRef();
    if (existingObj == obj || (existingObj && keepLive)) {
        handle.Clear(decRefs);
    } else {
        existing.Clear(decRefs);
        existing = handle;
        _RecordEstablishedIdentityStack(key);
    }
    return existingObj;
}

// Set the identity of ptr (which derives from TfWeakBase) to be the
// python object \a obj.  
void Tf_PyIdentityHelper::Set(void const *key, PyObject *obj) {

    TfAutoMallocTag2 tag("Tf", "Tf_PyIdentityHelper::Set");

    if (!key || !obj)
        return;

    // printf("Setting Python object id %zu with "
    //        "type %s to have identity %p\n",
    //        (size_t) obj, _GetTypeName(obj).c_str(), key);

    TfPyLock lock;
    _DeferredDecRefs decRefs;

    bool existed;
    // Hold a reference to the existing object while we report on it, since
    // _GetTypeName calls back into Python.
    pxr_boost::python::handle<> existing {
        pxr_boost::python::allow_null(
            _SetIdentity(key, obj, /* keepLive = */ false, &existed,
                         &decRefs)) };

    if (existed && existing.get() != obj &&
        (existing || !_identityRacesExpected)) {
        // CODE_COVERAGE_OFF Can only get here if there's a bug.
        TF_CODING_ERROR("Multiple Python objects for C++ object %p: "
                        "(Existing python object id %p with type %s, "
                        "new python object id %p with type %s)",
                        key, existing.get(),
                        existing ? _GetTypeName(existing.get()).c_str()
                                 : "expired",
                        obj, _GetTypeName(obj).c_str());
        _IssueMultipleIdentityErrorStacks(key);
        // CODE_COVERAGE_ON
    }
}

PyObject *Tf_PyIdentityHelper::SetOrGet(void const *key, PyObject *obj) {

    TfAutoMallocTag2 tag("Tf", "Tf_PyIdentityHelper::SetOrGet");

    if (!key || !obj) {
        Py_XINCREF(obj);
        return obj;
    }

    TfPyLock lock;
    _DeferredDecRefs decRefs;

    bool existed;
    if (PyObject *existing = _SetIdentity(
            key, obj, /* keepLive = */ true, &existed, &decRefs)) {
        return existing;
    }
    Py_INCREF(obj);
    return obj;
}

// Return a new reference to the python object associated with ptr.  If
// there is none, return 0.
PyObject *Tf_PyIdentityHelper::Get(void const *key) {
    if (!key) {
        return 0;
    }

    TfPyLock lock;
    std::lock_guard<Tf_PyMutex> guard(_GetIdentityMapMutex());
    _IdentityMap& _identityMap = _GetIdentityMap();
    _IdentityMap::iterator i = _identityMap.find(key);
    if (i == _identityMap.end()) {
        return 0;
    }

    // Returns a new reference, or null if the Python object has expired.
    return i->second.GetRef();
}


void
Tf_PyIdentityHelper::Erase(void const *key) {
    if (!key)
        return;
    TfPyLock lock;
    // Drop the identity's references after releasing the lock: that may
    // destroy objects that erase other identities.
    _DeferredDecRefs decRefs;
    std::lock_guard<Tf_PyMutex> guard(_GetIdentityMapMutex());
    _IdentityMap& _identityMap = _GetIdentityMap();
    _IdentityMap::iterator i = _identityMap.find(key);
    if (i == _identityMap.end())
        return;
    i->second.Clear(&decRefs);
    _identityMap.erase(i);
    _EraseEstablishedIdentityStack(key);
}


void Tf_PyIdentityHelper::Acquire(void const *key) {
    if (!key)
        return;

    TfPyLock lock;

    bool alreadyAcquired = false;
    bool expired = false;
    {
        std::lock_guard<Tf_PyMutex> guard(_GetIdentityMapMutex());
        _IdentityMap& _identityMap = _GetIdentityMap();
        _IdentityMap::iterator i = _identityMap.find(key);
        if (i == _identityMap.end())
            return;

        Tf_PyIdHandle &handle = i->second;
        if (handle.acquired) {
            alreadyAcquired = true;
        } else {
            // The reference returned here becomes the acquired reference.
            handle.acquired = handle.GetRef();
            expired = !handle.acquired;
        }
    }

    if (_identityRacesExpected) {
        return;
    }
    if (alreadyAcquired) {
        // CODE_COVERAGE_OFF Can only get here if there's a bug.
        TF_CODING_ERROR("Acquiring while already acquired!");
        // CODE_COVERAGE_ON
    } else if (expired) {
        // CODE_COVERAGE_OFF Can only get here if there's a bug.
        TF_CODING_ERROR("Acquiring Python identity with expired Python "
                        "object!");
        TfLogStackTrace("Acquiring Python identity with expired Python "
                        "object!");
        // CODE_COVERAGE_ON
    }
}

void Tf_PyIdentityHelper::Release(void const *key) {
    if (!key)
        return;

    TfPyLock lock;

    bool notAcquired = false;
    {
        // Drop the acquired reference after releasing the lock: that may
        // destroy objects that erase identities.
        _DeferredDecRefs decRefs;
        std::lock_guard<Tf_PyMutex> guard(_GetIdentityMapMutex());
        _IdentityMap& _identityMap = _GetIdentityMap();
        _IdentityMap::iterator i = _identityMap.find(key);
        if (i == _identityMap.end())
            return;

        Tf_PyIdHandle &handle = i->second;
        notAcquired = !handle.acquired;
        decRefs.Add(handle.acquired);
        handle.acquired = nullptr;
    }

    if (notAcquired && !_identityRacesExpected) {
        // CODE_COVERAGE_OFF Can only get here if there's a bug.
        TF_CODING_ERROR("Releasing while not acquired!");
        // CODE_COVERAGE_ON
    }
}


// TfRefBase calls these around the 1 -> 2 and 2 -> 1 reference count changes
// of objects owned by Python, so they serialize those changes with each other
// and with the identity changes they make.  PyGILState_Ensure provided that
// with the GIL; free-threaded Python needs a lock too.
//
// No Python code may run while holding that lock: C++ code may hold its own
// locks while changing reference counts (the SdfLayer registry, for example),
// and Python code can destroy objects that take those locks.  The GIL avoided
// this since such C++ code releases the GIL before blocking.  So identity
// changes made while holding the lock defer dropping Python references (see
// _DeferredDecRefs), and _UnlockPython drops them after releasing the lock.
static Tf_PyMutex &_GetUniqueChangedMutex()
{
    static Tf_PyMutex *mutex = new Tf_PyMutex();
    return *mutex;
}

static void _LockPython() {
    // Python may already be shut down -- if so, don't do anything.
    if (Py_IsInitialized()) {
        _pyLockStates.push_back(PyGILState_Ensure());
        if (_pyLockStates.size() == 1) {
            _GetUniqueChangedMutex().lock();
        }
    }
}
static void _UnlockPython() {
    // Nothing to do if Python was shut down when _LockPython was called.
    if (_pyLockStates.empty()) {
        return;
    }
    PyGILState_STATE state = _pyLockStates.back();
    _pyLockStates.pop_back();
    if (_pyLockStates.empty()) {
        _GetUniqueChangedMutex().unlock();
        // Python may already be shut down -- if so, leak these references.
        // Dropping them may lock again and defer more.
        vector<PyObject *> decRefs;
        while (Py_IsInitialized() && !_pendingDecRefs.empty()) {
            decRefs.swap(_pendingDecRefs);
            for (PyObject *obj: decRefs) {
                Py_DECREF(obj);
            }
            decRefs.clear();
        }
    }
    // Python may already be shut down -- if so, don't release.
    if (Py_IsInitialized()) {
        PyGILState_Release(state);
    }
}

static Tf_PyMutex &_GetOwnershipCacheMutex()
{
    static Tf_PyMutex *mutex = new Tf_PyMutex();
    return *mutex;
}

void
Tf_PyOwnershipPtrMap::Insert(TfRefBase *refBase, void const *uniqueId)
{
    TfAutoMallocTag2 tag("Tf", "Tf_PyOwnershipPtrMap::Insert");
    static std::once_flag once;
    std::call_once(once, [](){
            TfRefBase::UniqueChangedListener l;
            l.lock = _LockPython;
            l.unlock = _UnlockPython;
            l.func = Tf_PyOwnershipRefBaseUniqueChanged;
            TfRefBase::SetUniqueChangedListener(l);
        });

    // Record uniqueId before asking for notifications, which Lookup it.
    {
        std::lock_guard<Tf_PyMutex> guard(_GetOwnershipCacheMutex());
        _cache[refBase] = uniqueId;
    }

    // Make sure we get called when the object's refcount changes from 2 ->
    // 1 or from 1 -> 2.  This needs the listener's lock.
    _LockPython();
    refBase->SetShouldInvokeUniqueChangedListener(true);
    _UnlockPython();
}

void const *
Tf_PyOwnershipPtrMap::Lookup(TfRefBase const *refBase)
{
    std::lock_guard<Tf_PyMutex> guard(_GetOwnershipCacheMutex());
    _CacheType::iterator i = _cache.find(refBase);
    if (i != _cache.end())
        return i->second;
    // CODE_COVERAGE_OFF Can only happen if there's a bug.
    return 0;
    // CODE_COVERAGE_ON
}

void
Tf_PyOwnershipPtrMap::Erase(TfRefBase *refBase)
{
    // Stop listening to when ptr's uniqueness changed.  This needs the
    // listener's lock.
    _LockPython();
    refBase->SetShouldInvokeUniqueChangedListener(false);
    _UnlockPython();
    std::lock_guard<Tf_PyMutex> guard(_GetOwnershipCacheMutex());
    _cache.erase(refBase);
}

void Tf_PyOwnershipRefBaseUniqueChanged(TfRefBase const *refBase,
                                        bool isNowUnique)
{
    // Python may already be shut down -- if so, don't do anything.
    if (!Py_IsInitialized())
        return;

    void const *uniqueId = Tf_PyOwnershipPtrMap::Lookup(refBase);

    if (!uniqueId) {
        // CODE_COVERAGE_OFF Can only happen if there's a bug.
        TF_CODING_ERROR("Couldn't get uniqueId associated with refBase!");
        TfLogStackTrace("RefBase Unique Changed Error");
        // CODE_COVERAGE_ON
    } else {
        if (isNowUnique)
            Tf_PyIdentityHelper::Release(uniqueId);
        else
            Tf_PyIdentityHelper::Acquire(uniqueId);
    }
}

PXR_NAMESPACE_CLOSE_SCOPE
