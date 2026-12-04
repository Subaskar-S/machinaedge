"""A small sliding-window limit for the demo fault endpoints.

The fault buttons change the state of the simulator for everyone watching, so a public demo caps
how often they can be pressed. One bucket for the whole process: behind a reverse proxy every
request arrives from the proxy, so a per-address limit would not tell visitors apart anyway.
"""

import time
from collections import deque
from collections.abc import Callable

WINDOW_SECONDS = 60.0


class SlidingWindowLimit:
    """Allows at most `limit` events in any `window` seconds. `limit` 0 means no limit."""

    def __init__(
        self,
        limit: int,
        window: float = WINDOW_SECONDS,
        clock: Callable[[], float] = time.monotonic,
    ) -> None:
        self._limit = limit
        self._window = window
        self._clock = clock
        self._events: deque[float] = deque()

    def try_acquire(self) -> bool:
        """Records an event and returns True, or returns False without recording when full."""
        if self._limit <= 0:
            return True
        now = self._clock()
        while self._events and now - self._events[0] >= self._window:
            self._events.popleft()
        if len(self._events) >= self._limit:
            return False
        self._events.append(now)
        return True

    def retry_after(self) -> int:
        """Whole seconds until a new event would be allowed (0 when it already is)."""
        if self._limit <= 0 or len(self._events) < self._limit:
            return 0
        remaining = self._window - (self._clock() - self._events[0])
        return max(1, int(remaining) + 1)
