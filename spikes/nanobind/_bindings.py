"""The compiled engine, from whichever binding backend was built."""

import os as _os

if _os.environ.get("INFOMAP_BINDING", "nanobind") == "swig":
    from ._swig import *  # noqa: F403
    from ._swig import _drain_log_queue as _drain_log_queue  # noqa: PLC0414
    from ._swig import _set_log_callback as _set_log_callback  # noqa: PLC0414
else:
    from ._infomap_nb import *  # noqa: F403
    from ._infomap_nb import _drain_log_queue as _drain_log_queue  # noqa: PLC0414
    from ._infomap_nb import _set_log_callback as _set_log_callback  # noqa: PLC0414

__all__ = [name for name in globals() if not name.startswith("_")]
