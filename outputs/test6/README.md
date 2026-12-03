# Test 6: no root

**Result: PASS** (board run, 2026-11-29)

Setup: root powered off. N1 (uid 1cbd7e1b9accdb76) logged over RTT. Three
other unregistered nodes were also powered (uids c0be0a54b95382c4,
b6e9a3dcf7ea7756, 4af990155c3fd72e), so this shows 4 nodes and no root.

`N1.log` covers 00:00:46.7 to 00:02:16.1 of N1's uptime (the first 46 s,
including the START line, were not in the saved file).

What shows the pass:

- N1 sweeps -20 to +8 dBm, 3 probes per level (`DISCOVERY_PROBE`, `TX type=PROBE`
  from 255:254 to 255:255).
- No board answers: there is no `RX type=HEARTBEAT`, so each sweep ends with
  `DISCOVERY_EMPTY` (00:01:03.6, 00:01:35.9, 00:02:08.3) and starts again.
- No `REGISTERED` and no `TX type=DATA` anywhere in the log.
- `DROP type=PROBE error=-22` lines are N1 ignoring the other nodes' probes:
  only registered boards answer probes. This is not an invalid-packet drop.

## Files

- `N1.log`: the full log as saved (469 lines).
- `N1_trimmed.log`: the same log with only N1's own lines (its probes and the
  `DISCOVERY_EMPTY` lines). The `RX type=PROBE` / `DROP type=PROBE` lines for
  the other three nodes' probes were removed with
  `grep -v -e "RX type=PROBE" -e "DROP type=PROBE"`. Nothing else was changed.

For the report, one sweep is enough as an excerpt (saved as `test6_excerpt.log`, colour codes removed): lines from
`DISCOVERY_PROBE power_dbm=-20 attempt=1/3 seq=49` to the `DISCOVERY_EMPTY`
at 00:01:35.9 in `N1_trimmed.log`.
