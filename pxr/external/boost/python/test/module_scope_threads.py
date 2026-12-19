"""
Initialize two modules on different threads at once.  Each module defines a
function, waits until the other module's initialization reaches the same
point, defines another function, and waits again, so that neither finishes
while the other defines its contents.  Both functions must be in the module
that defined them.

>>> import sys, threading, types
>>> barrier = threading.Barrier(2, timeout=30)
>>> sys.modules['module_scope_threads_sync'] = types.SimpleNamespace(
...     wait=barrier.wait)
>>> errors = []
>>> def load(name):
...     try:
...         __import__(name)
...     except Exception as exc:
...         errors.append(exc)
>>> names = ['module_scope_threads_ext', 'module_scope_threads_other_ext']
>>> threads = [threading.Thread(target=load, args=(n,)) for n in names]
>>> for t in threads: t.start()
>>> for t in threads: t.join()
>>> errors
[]
>>> for name in names:
...     module = sys.modules[name]
...     print(name, sorted(n for n in dir(module) if n.startswith('defined')))
module_scope_threads_ext ['defined_after_wait', 'defined_before_wait']
module_scope_threads_other_ext ['defined_after_wait', 'defined_before_wait']
"""


def run(args = None):
    import sys
    import doctest

    if args is not None:
        sys.argv = args
    return doctest.testmod(sys.modules.get(__name__))

if __name__ == '__main__':
    print("running...")
    import sys
    status = run()[0]
    if (status == 0): print("Done.")
    sys.exit(status)
