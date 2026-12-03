# Demo 12.2, test 9 and test 8: a new cluster

**Result: PASS** (board runs, 2026-11-29, normal images, no cluster limit)

The new cluster formed by radio range: X (uid 1cbd7e1b9accdb76) was placed next
to 1:3 (uid b6e9a3dcf7ea7756) and away from the root, so its power sweep found
1:3 at a lower power than the root and it joined through 1:3. With one J-Link,
the same join was repeated three times with the RTT logger on a different board
each time. Every run gives the same result: router 1:3, network 2, cluster head 2:254.

| File | Board logged | Capture of the same run |
| --- | --- | --- |
| `router.log` / `router_excerpt.log` | 1:3, the router | `router_run.pcapng` |
| `joiner.log` / `joiner_excerpt.log` | X, from boot | `joiner_run.pcapng` |
| `root.log` / `root_excerpt.log` | root (attached while running) | `root_run.pcapng` |

Full logs are as saved (with terminal colour codes). Excerpts have the colour
codes, periodic heartbeats, other boards' probe replies, DATA and the harmless
IPv6 `DROP` lines removed. `router.log` starts with a few lines left over from
boot; its live part starts at 00:12:00.

## The 12.2 sequence

| Step | Board | Line |
| --- | --- | --- |
| Unregistered node sends a probe | X | `DISCOVERY_PROBE …`, then `CANDIDATE parent=1:3 hop=1 rssi=-78 tested_dbm=-8` |
| Registered node (not root, not a cluster head) answers | 1:3 | `RX type=PROBE … uid=1cbd…`, `TX type=HEARTBEAT src=1:3 dst=255:254` |
| Unregistered node sends a join request | X | `PARENT_SELECTED parent=1:3 hop=2`, `STATE PROBING -> WAITING_FOR_JOIN_RESPONSE`, `TX type=JOIN_REQ dst=1:3` |
| Registered node starts a network ID request | 1:3 | `NETID_REQUEST joiner_uid=1cbd… router=1:3`, `TX type=NETID_REQ src=1:3 dst=1:254` |
| Root receives the request | root | `RX type=NETID_REQ src=1:3`, `NETID_REQ_ROOT router=1:3 joiner_uid=1cbd…` |
| Root answers with a network ID | root | `NETWORK_RESERVE network=2 clusterhead=2:254`, `TX type=NETID_RESP dst=1:3 assigned=2:254` |
| The requesting node receives it | 1:3 | `RX type=NETID_RESP assigned=2:254`, `NETID_RECEIVED network=2`, `NETWORK_ROUTE network=2 via=2:254`, `TX type=JOIN_RESP dst=2:254 assigned=2:254` |
| Joiner gets the new network and becomes cluster head | X | `RX type=JOIN_RESP assigned=2:254`, `Interface UP … address=0x02FE`, `CLUSTERHEAD network=2 address=2:254 router=1:3`, `STATE WAITING_FOR_JOIN_RESPONSE -> CLUSTERHEAD`, `TX type=JOIN_ACK dst=1:254` |
| Requesting node becomes a router | 1:3 | `ROUTER between network=1 and network=2`, `STATE REGISTERED -> ROUTER` |
| Root confirms | root | `NETWORK_ACTIVE network=2`, then `NETWORK id=2 clusterhead=2:254 router=1:3` and `TREE address=2:254 parent=1:3 hop=2 … role=CLUSTERHEAD`, `TREE address=1:3 … role=ROUTER` |

`joiner_excerpt.log` also shows the node states for demo 12.1:
UNREGISTERED → PROBING → WAITING_FOR_JOIN_RESPONSE → (CLUSTERHEAD here).

## Wireshark

In `joiner_run.pcapng` at 38.37 s and `router_run.pcapng` at 43.88 s, filter
`oztree.type >= 3`: JOIN_REQ (3) 255:254 → 1:3, NETID_REQ (7) 1:3 → 1:254,
NETID_RESP (8) 1:254 → 1:3 assigned 0x02fe, JOIN_RESP (4) 1:3 → 2:254, then the
JOIN_ACK (5) from 2:254 twice: once to 1:3 and once relayed by 1:3 to the root.

## Test 8: data forwarding — PASS

In `router.log`, from 00:12:24 every `RX type=DATA src=2:254 dst=1:254` is
followed by `TX type=DATA src=2:254 dst=1:254` (44 of 44 relayed). X's log
shows `TX type=DATA src=2:254 dst=1:254` to its parent 1:3, and the root logs
`TREE address=2:254 … received=…`.

## Test 9 note

The assignment suggests limiting the root to 2 members to force a new cluster.
Here no limit was needed: the cluster formed because X could reach 1:3 at lower
power than the root (`NODE_TEST_CLUSTER_LIMIT` stayed 0).
