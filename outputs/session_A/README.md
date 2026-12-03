# Session A: normal images (tests 1, 2, 3)

Board run, 2026-11-29. Root (uid aad29b2712797f66) logged over RTT from boot;
the nRF sniffer captured channel 15 for the same run. No cluster limit (253).

| File | What it is |
| --- | --- |
| `root_A.log` | Full root RTT log as saved (4507 lines, has terminal colour codes) |
| `root_A_key.log` | Colour codes removed; only START, RESERVE, ACTIVE, RELEASE, NETID/NETWORK, REMOTE_NODE, DUP_, MISSING lines, plus the last ROOT_STATUS block |
| `test1_excerpt.log` | Root log lines 92-195 (first node's whole join), colour codes and the root's own periodic HEARTBEAT broadcasts removed |
| `session_A.pcapng` | Sniffer capture of the whole run (open with `tools/oz_tree.lua` installed) |

## Addresses given out (from `root_A_key.log`)

| Time | UID | Got | How |
| --- | --- | --- | --- |
| 01:42 | b311f9a4769b66a0 | 1:1 | joined the root |
| 02:25 | 4af990155c3fd72e | 1:2 | joined the root |
| 03:25 | 1cbd7e1b9accdb76 | 2:254 | joined through 1:1, so 1:1 became a router and the root gave out network 2 |
| 04:28 | b6e9a3dcf7ea7756 | 1:3 | joined the root |
| 05:18 | c0be0a54b95382c4 | 3:254 | joined through 1:3 (network 3, router 1:3); one duplicate NETID_REQ got `DUP_NETID` with the same network |
| 06:00-06:02 | c0be…, b6e9… | released | both unplugged: `RELEASE address=3:254`, `RELEASE_NETWORK network=3`, `RELEASE address=1:3` |
| 06:53 | b6e9a3dcf7ea7756 | 3:254 | joined through 1:1 (network 3 reused after release) |
| 06:56 | c0be0a54b95382c4 | 3:1 | joined cluster head 3:254 (hop 3) |

Final tree (07:10): 1:1 ROUTER, 1:2 MEMBER, 2:254 CLUSTERHEAD, 3:254 CLUSTERHEAD,
3:1 MEMBER at hop 3. Data from 3:1 reaches the root through 3:254 and 1:1.

## Results

- **Test 1 single join: PASS.** `test1_excerpt.log` shows the 12.1 order for
  b311…: RX PROBE → TX HEARTBEAT (src 1:254) → RX JOIN_REQ (parent 1:254) →
  RESERVE 1:1 → TX JOIN_RESP assigned 1:1 → RX JOIN_ACK src 1:1 → ACTIVE 1:1 →
  DATA_ROOT seq 1, 2, 3 …
- **Test 2 multiple nodes: PASS.** Five boards got five different addresses
  (1:1, 1:2, 1:3, 2:254, 3:254), each address once.
- **Test 3 simultaneous join: not shown yet.** After the power cycle the two
  boards joined 3.5 s apart, but through different parents (one made a new
  cluster, the other joined it), so the root never had two JOIN_REQs at once.
  Repeated with both boards close to the root: see `../test3/` (PASS).
- Also shown: duplicate NETID_REQ handled (`DUP_NETID`), a lost cluster head
  releases its address and network after 16 s, a released network ID is reused,
  and 3-hop data forwarding (test 8).

## Why two boards started new clusters without a cluster limit

From the capture (heartbeat replies carry the RSSI the parent measured on the
probe):

- 1cbd… heard 1:1 well enough (≥ -80 dBm on 2 of 3 replies) already at -12 dBm,
  but the root only at -4 dBm (worst root reply -79 dBm). The root needed 8 dB
  more transmit power and its estimated link at 0 dBm was about -75 dBm, so the
  parent rule (hop when the nearer-hop parent needs more than 5 dB extra and
  is weaker than -60 dBm) picked 1:1.
- c0be… was very close to 1:3 (-67 dBm at -20 dBm, rising to -47 dBm) and far
  from 2:254 (-97 dBm at -20 dBm, only -78 dBm at +4 dBm). It qualified with
  1:3 at -20 dBm and with 2:254 only at +4 dBm, so it hopped through 1:3.
  Joining a board that is not a cluster head always starts a new cluster.

So the boards followed the parent rule; the root was simply weaker to reach
than the nodes were to each other (root links -73 to -95 dBm). On those weak links 4-7 % of
DATA was lost (1:1: 21 of 325, 1:2: 11 of 281; `MISSING` lines).

## Other notes

- `DROP invalid_packet error=-122` (81 times) are frames of the wrong length
  (-EMSGSIZE). The capture shows they are 6LoWPAN/ICMPv6 frames (neighbour
  solicitation, router solicitation, MLD) that Zephyr's IPv6 stack sends by
  itself after a node sets its short address. The root ignores them correctly.
