# Test 3: simultaneous join

**Result: PASS** (board run, 2026-11-29, root log attached while running)

Setup: the two network-3 boards (b6e9a3dcf7ea7756 and c0be0a54b95382c4) were
unplugged, the root released their addresses and network 3 (00:23:12-00:23:13),
then both were placed about 10 cm from the root and powered at the same moment.

| Root time | Line |
| --- | --- |
| 00:24:15.613 | `RX type=JOIN_REQ … uid=b6e9a3dcf7ea7756 rssi=-48` → `RESERVE address=1:3` |
| 00:24:15.643 | `ACTIVE address=1:3` |
| 00:24:16.716 | `RX type=JOIN_REQ … uid=c0be0a54b95382c4 rssi=-52` → `RESERVE address=1:4` |
| 00:24:16.750 | `ACTIVE address=1:4` |
| 00:24:17.748 | `ROOT_STATUS active_nodes=4 pending_joins=0`; TREE shows 1:3 and 1:4 with different UIDs |

The two JOIN_REQs reached the root 1.1 s apart and got different addresses.
Each join finished in about 30 ms, so the first was already ACTIVE when the
second arrived; the case where two reservations are pending at once is covered
by the host test `03_simultaneous_join`. The capture (`test3.pcapng`, filter
`oztree.type >= 3 && oztree.type <= 5`) shows the same two JOIN_REQ / JOIN_RESP /
JOIN_ACK exchanges at 88.2 s and 89.3 s.

Files: `root_test3.log` (full, with colour codes; starts mid-run at 00:07:16
because the logger attached to a running root), `test3_excerpt.log` (colour
codes, DATA, periodic heartbeats and the harmless IPv6 `DROP invalid_packet
error=-122` lines removed), `test3.pcapng`.
