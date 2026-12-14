# Board evidence (IEEE802_15_4SendReceive)

Real-board serial (RTT) logs and Wireshark notes for the report, collected on
2026-11-29 with 1 root + 5 nodes (OzturkLab nRF52840, NCS v3.4.0) and the nRF
802.15.4 sniffer on channel 15. These are board measurements, not the host
simulation in `tests/host`.

One J-Link was used, so each log comes from one board. Wireshark captures show
all boards at once.

## Boards

| Label | Role / image | UID | Address it got |
| --- | --- | --- | --- |
| R | Root | aad29b2712797f66 | 1:254 |
| ? | Node | b311f9a4769b66a0 | 1:1 (session A) |
| N1 | Node | 1cbd7e1b9accdb76 | 2:254 (session A) |
| ? | Node | c0be0a54b95382c4 | 3:254, then 3:1 (session A) |
| ? | Node | b6e9a3dcf7ea7756 | 1:3, then 3:254 (session A) |
| ? | Node | 4af990155c3fd72e | 1:2 (session A) |

## Results

| Test | Result | Log | What shows it |
| --- | --- | --- | --- |
| 6 No root | PASS | [test6](test6/) | 3 sweeps end in `DISCOVERY_EMPTY`; no `REGISTERED`, no DATA |
| 1 Single join | PASS | [session_A](session_A/) | `test1_excerpt.log`: PROBE → HEARTBEAT → JOIN_REQ → RESERVE 1:1 → JOIN_RESP → JOIN_ACK → ACTIVE → DATA |
| 2 Multiple nodes | PASS | [session_A](session_A/) | 5 boards, 5 unique addresses |
| 3 Simultaneous join | PASS | [test3](test3/) | two JOIN_REQs 1.1 s apart → RESERVE 1:3 and 1:4, different UIDs |
| 4 Lost response | PASS | [sessionB](sessionB/) | first JOIN_RESP dropped, retry joins 1:1 |
| 5 Duplicate request | PASS | [sessionB](sessionB/) | DUP_JOIN, same address, one RESERVE |
| 7 Invalid packet | PASS | [sessionB](sessionB/) | error=-22 (XZ) and -123 (packet version 1) dropped |
| 8 Data forwarding | PASS | [demo12_2](demo12_2/) | router 1:3 relays every DATA from 2:254 to 1:254; 3-hop 3:1 data in session_A |
| 9 New cluster | PASS | [demo12_2](demo12_2/) | formed by range, no member limit: X joined via 1:3 and became 2:254 |
| Demo 12.1 | PASS | [session_A](session_A/), [demo12_2](demo12_2/) | root side in `test1_excerpt.log`; node states in `joiner_excerpt.log` |
| Demo 12.2 | PASS | [demo12_2](demo12_2/) | router, joiner and root logs of the same join, plus captures |
