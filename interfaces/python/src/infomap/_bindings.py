import os as _os

# The same names from either binding, so that one can be compared with the other.
if _os.environ.get("INFOMAP_BINDING") == "c":
    from ._capi import *  # noqa: F403
    from ._capi import _drain_log_queue as _drain_log_queue
    from ._capi import _set_log_callback as _set_log_callback
else:
    from ._swig import *  # noqa: F403

    # Star-import skips underscore-prefixed names; the private engine hooks the
    # package layers need are re-exported explicitly.
    from ._swig import _drain_log_queue as _drain_log_queue
    from ._swig import _set_log_callback as _set_log_callback

__all__ = [name for name in globals() if not name.startswith("_")]
