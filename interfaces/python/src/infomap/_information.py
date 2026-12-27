"""Information measures of a probability distribution, in bits."""

from math import log2


def plogp(p):
    """Compute ``x * log2(x)`` for each value in ``p``.

    Parameters
    ----------
    p : iterable of float
        Probabilities.

    Returns
    -------
    generator of float
        ``x * log2(x)`` for each ``x`` in ``p``, or ``0`` where ``x <= 0``.
    """
    return (x * log2(x) if x > 0 else 0 for x in p)


def entropy(p):
    """Compute the Shannon entropy of a probability distribution in bits.

    Parameters
    ----------
    p : iterable of float
        Probabilities.

    Returns
    -------
    float
        The entropy ``-sum(x * log2(x) for x in p)``.
    """
    return -sum(plogp(p))


def perplexity(p):
    """Compute the perplexity of a probability distribution.

    The perplexity is ``2 ** entropy(p)``, interpretable as the effective
    number of outcomes in the distribution.

    Parameters
    ----------
    p : iterable of float
        Probabilities.

    Returns
    -------
    float
        The perplexity.
    """
    return 2 ** entropy(p)
