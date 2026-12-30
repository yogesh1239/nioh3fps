# MaxFPS (experimental): running the game above 120 updates per second

The game updates at most 120 times a second and draws only when an update has
published a new packet. Lockstep already runs one update per drawn frame and
scales it by real elapsed time (`r`), but the game's own limiter still waits
1/120 s between updates. `MaxFPS` (120 to 240, default 120) shortens that wait.
At 120 the limiter is not hooked at all.

## Where it sits

One update tick runs on one thread:
`H1 (clock) -> frame 0x63dff0 { H2 and other updates, limiter wait, publish }`.
The limiter computes `period = qpc_freq / fps` once (`0x63e2cd`), stores it at
`0x63e2d4` and waits, helping with jobs, until that long after the previous
wait ended. The hook changes only that stored period. The FPS value itself,
which everything else reads, stays 120.

So the decision made at H1 of tick n sets the wait at the end of tick n, and
that wait is measured by H1 and H2 of tick n+1.

## Rules

1. `lockstep_period` returns the shorter period only when this tick is armed,
   this thread is inside a frame paired with H1 and the native period is the
   120 one. Otherwise it returns the native period. `g_short_wait` records
   which, until the next limiter wait.
2. The game's own step (1/fps, r = 1) is only right after its own full wait.
   After a shortened wait, any H1 or H2 that would have used r = 1 uses the
   real time since its own last entry instead, and never more than r = 1. This
   is the one tick after a disarm; its own wait is already a full one. The P2
   stub normally applies r2 only at 120; with MaxFPS raised it applies it at any
   rate, because a switch to 60 is one of those ticks (r2 is 1 on all others).
3. `ScaleMin` still limits r. Time rounded up by it is remembered and taken
   back from the next ticks, so uneven frames cannot add up to extra speed.
   MaxFPS is limited to 120/ScaleMin and needs TimingMode=Raw.
4. Unarmed, the "more than 125 frames a second" check is unchanged. While armed
   it would reject the raised rate itself, so it is replaced by a count: more
   than 24 selected render beats in 16 updates means frames are being shown
   twice, so disarm. This is a safeguard, not frame generation support.
5. The gate's wait budget (2.5 median frames) is never less than 2.5/120 s, so
   ordinary spikes at 240 do not count as three timeouts and a backoff.
6. If the limiter code is not found or the hook fails, the limit stays 120.

## Timers that count updates instead of time

These never look at the frame rate and are not corrected. Below 120 they
already run slow; above it they run fast, up to twice as fast at 240. Addresses
are the 2.0.2.0 build's.

| Code | What it is |
|-|-|
| 0x43837c, 0x2977144, 0x2977014 | rumble length, pattern and hold-off |
| 0x435864, 0x55dbf0 | idle mouse and cursor auto-hide |
| 0x437cd8 | input device refresh |
| 0x5acb36 | stage load / respawn transition |
| 0x398e1f, 0x3992de | short light and colour fades |
| 0x1fc122c | streaming, 3-tick countdown |
| 0x841eb3 | shader time, if it is stepped per update |

The rolling average at 0x12b619 (0x5a8170 in 3.1.1.0) stores at least one
sample per update, so at 240 it smooths over half as long. It is an average, so
its value is not doubled. Counters that never read the frame rate cannot be
listed from the code; anything else that feels fast should be compared with F10.

A few integer consumers use the native rate for the single tick after a
disarm: at most 4.2 ms of one timer, once per disarm. That tick's own step is
also never less than a tenth of 1/fps, because game code may divide by it, so a
very short one can gain up to 0.8 ms (1.7 ms after a switch to 60).
