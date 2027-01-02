Errors
======

.. currentmodule:: infomap

Every failure that the engine reports, such as an unreadable input file, an
option conflict, or an unwritable output path, is raised as an
:class:`InfomapError` or one of its subclasses, with the engine's message::

    import infomap

    try:
        result = infomap.run("network.net")
    except infomap.NetworkParseError as error:
        print(f"Bad input file: {error}")
    except infomap.InfomapError as error:
        print(f"Infomap failed: {error}")

An invalid argument value to the Python API raises :class:`ValueError` or
:class:`TypeError` as usual.

Compatibility
-------------

Through 2.x, :class:`InfomapError` also derives from :class:`RuntimeError`, and
:class:`NotRunError` from :class:`ValueError`, which is what the Python API raised
before these classes existed. That ends in 3.0, so catch :class:`InfomapError` or a
subclass.

The taxonomy
------------

.. autoexception:: InfomapError

.. autoexception:: NetworkParseError

.. autoexception:: NotRunError

.. autoexception:: StaleResultError
