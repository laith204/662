# IEEE 802.15.4 Data Collection Tree

This application connects nRF52840 boards (OzturkLab board) in a cluster tree.
The root (1:254) hands out addresses and collects sensor readings. A new node
listens for its neighbors' heartbeats for 4 s, picks a parent, joins through
it, and sends one reading per second toward the root. It only sends a PROBE
(at +8 dBm) if a listen window heard nobody. A node that joins through an
ordinary member starts a new cluster and becomes its cluster head (N:254).

Boards use channel **15** and PAN **0x1234**. Packets use protocol version 5:
a 12-byte common header plus a per-type body, 22 to 31 bytes in total.

| Folder | What's in it |
| --- | --- |
| `IEEE802_15_4SendReceive/` | Firmware (Zephyr / nRF Connect SDK v3.4.0) and the OzturkLab board files |
| `tools/oz_tree.lua` | Wireshark Lua plugin that decodes our packets field by field |
| `outputs/version5/` | RTT logs and Wireshark captures for the report (current, v5) |
| `outputs/Version_4/` | Older run with the previous protocol (v4, power sweep), kept for reference |

## Build and flash

Set `NODE_ROLE` in `IEEE802_15_4SendReceive/src/main.c` to `ROLE_ROOT` or
`ROLE_NODE`, then build and flash with nRF Connect for VS Code (board: OzturkLab
nRF52840). Test builds are switched in `src/app_config.h`
(`NODE_TEST_CLUSTER_LIMIT`, `NODE_TEST_DROP_TYPE`, `NODE_TEST_DROP_COUNT`,
`NODE_TEST_INVALID_PROBES`, `NODE_TEST_HIDE_ROOT`).

## Evidence

The report's tests use one root and three nodes. Each session's logs, captures
and line numbers are listed in `outputs/version5/README.md`.