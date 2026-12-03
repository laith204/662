# Session B: fault builds (tests 4, 5, 7)

Root built with `NODE_TEST_DROP_TYPE 4`, `NODE_TEST_DROP_COUNT 1` (drops the first JOIN_RESP after boot).
Node 1cbd7e1b9accdb76 built with `NODE_TEST_INVALID_PROBES 2` (one "XZ" bad-signature probe and one version-1 probe at boot).
Node c0be0a54b95382c4 is a normal build.

Files:
- `root_sessionB.log`: full root RTT log, as captured.
- `sessionB_excerpt.log`: key lines only (colour codes stripped; heartbeats and the harmless -122 IPv6 ND/MLD drops removed).
- `sessionB.pcapng`: sniffer capture. Started after c0be had joined, so it shows the 1cbd join and the bad frames, not the dropped response.

| Test | Result | Evidence (root log) |
|---|---|---|
| 4 Lost response | PASS | 39.723 RESERVE 1:1 for c0be txn=2, then `TEST_DROP type=4` (JOIN_RESP not sent on air). 40.720 the node retries the same JOIN_REQ, gets a JOIN_RESP, JOIN_ACK at 40.753, `ACTIVE address=1:1`. |
| 5 Duplicate request | PASS | The retry at 40.720 has the same uid and txn=2. Root logs `DUP_JOIN address=1:1` and resends the same address; only one RESERVE for c0be in the whole log, no second address used. |
| 7 Invalid packet | PASS | After 1cbd was reset: 02:14.330 `DROP invalid_packet error=-22` (EINVAL, bad "XZ" signature) and 02:15.804 `error=-123` (EPROTONOSUPPORT, version 1). Also 01:20.638 `error=-123` from its first boot. Root keeps running; c0be stays ACTIVE throughout. |

The pcap holds the bad frames from both boots: two frames starting `58 5a 04` ("XZ") and two starting `4f 5a 01` ("OZ", version 1). In Wireshark, filter `frame contains "XZ"` or `frame contains 4f:5a:01`.

The 02:25 `RELEASE address=1:2` is the root timing out 1cbd after it was reset, as expected.
