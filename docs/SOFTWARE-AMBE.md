# Software AMBE edition — experimental

Goal: bidirectional D-STAR AMBE 3600x2400 and DMR AMBE+2 3600x2450 conversion on CPU without USB vocoders or AMBED hardware. Preserve main and existing hardware mode.

Candidate: https://github.com/arancormonk/mbelib-neo (verify and pin a revision with both encoders); alternative DMR codec: https://github.com/MW0MWZ/OpenDMR. Review component licenses, patent status and distribution rights before bundling or releasing binaries.

Architecture: inspect XLXD transcoder interface; implement optional local software backend with per-stream encoder and decoder state, 160-sample 8 kHz PCM frames, explicit bit packing and FEC, bounded queues and stream cleanup. Preserve existing network protocols, module routing, identity, access controls and hardware backend. Fail closed on codec errors; never silently substitute invalid frames. No external listener by default.

Validation gates: build pinned dependencies on x86-64 and ARM64; known-vector and frame packing tests; speech quality and real-time benchmarks; concurrent module isolation; packet loss and malformed frame tests; hardware interoperability on private reflector before public deployment. Add installer backend selection and dashboard metrics after core tests pass. No production migration or service restart authorized by this design commit.

## Experimental local backend — development checkpoint 1

Build flag `XLXD_SOFTWARE_AMBE` is opt-in through `xlxd/src/makefile.software`.
The ordinary makefile still builds hardware mode. The separate executable
`xlxd-software` has no installation target, defaults to 26 modules, and does
not open an AMBED controller or per-stream network socket. Each module's open
packet stream has a private encoder and decoder; the codec runs synchronously
under the existing stream mutex to preserve ordering. Rev2 peers supplying both
formats bypass conversion. The original voice bytes remain unchanged.
Unrecoverable API errors stop forwarding voice for that stream until its
terminator/close; this deliberately favors no invalid frames over availability.
The source codec's documented loss concealment can still synthesize PCM;
it is not a substitute for explicit network packet-loss testing.

### Research dependency pins

- mbelib-neo: `9366601040556d1ccd65996ba98343bcc7971065` (2.6.16).
- pffft-neo: `e8596da7ce2b28b325b3224bf95bcf88427aefbb` from the pinned mbelib-neo dependency file.
- Upstream PFFFT archive SHA-256: `db95437f1deb7022cc5c551a35743e94635c6bf9e1124c6ab710a7ba727a7c09`.
  Git blob hashes were checked for selected dependency source files; the upstream tarball itself was not downloaded.
- DMR dibit layout: DSD Neo revision `ef938d85cfe85d56eb3212c0f7eaad54d3e4111b`
  (see SOFTWARE-AMBE-INTERLEAVE-LICENSE.txt).

No codec source or binary is vendored or distributed by this change. Prepare a
verified local codec build with these pins before using the experimental makefile.
This checkout does not establish patent clearance, distribution rights, or
release readiness. No production deployment is authorized.

### Offline development build

From repository root, with absolute paths to the verified codec source include
directory, generated version header include directory, and local library:

```sh
make -C xlxd/src -f makefile.software -j4 test-streams \
  MBE_INCLUDE=/path/to/mbelib-neo/include \
  MBE_GENERATED_INCLUDE=/path/to/build/include \
  MBE_LIBRARY=/path/to/libmbe.so
python3 tests/software-ambe-listeners.py \
  --mbe-include /path/to/mbelib-neo/include \
  --mbe-generated-include /path/to/build/include \
  --mbe-library /path/to/libmbe.so
```

Use clean builds when changing codec headers, compilers or flags. No sudo,
installer, production configuration, or radio access is needed for these tests.

### Observed results (2026-12-23, x86-64, GCC/G++ 14.2)

- Normal hardware-mode local DMR-only and combined D-STAR/DMR listener
  regression passed; default hardware build unchanged except adding an empty
  conditional source translation unit and a module-count override guard.
- Experimental 26-module executable compiled and linked with a manually built
  scalar codec library; loopback DExtra and DMR listeners started and AMBED
  controller port remained unbound.
- 72 one-hot DMR packed-bit round trips passed. All 26 actual reflector module
  stream objects processed 24 synthetic frames in each direction (624 per
  direction); output matched single-stream references under concurrent execution.
  All 26 final outputs were distinct in each direction. Native codec bytes,
  packet IDs, D-STAR slow data sync/filler, header/end ordering, and reopen state
  matched expectations. DMR triplets and DExtra frame encoder/parser round trips
  preserved voice bytes; these are internal wire-format checks, not live radio
  or independent protocol certification.
- Generated speech diagnostics: three synthetic voices, 506 frames per direction,
  zero clipped samples across all six output recordings. Envelope correlations
  after coarse delay alignment ranged 0.9307–0.9739, estimated lag 40 ms.
  Speech recognition was unavailable (missing acoustic model). These metrics
  do not establish intelligibility or perceptual quality.
- The test helper rejects null and non-nine-byte buffers without touching output.
  Full malformed protocol packets, packet loss, live routing, RF interoperability,
  ARM64 builds, real-time deadlines under realistic loads, independent speech
  listening, security and licensing gates remain open.

This is an experimental development milestone, NOT a release. Do not install
or promote to production until the remaining gates are verified.

## Development checkpoint 2 — loss-aware cross-mode routing

The experimental packet stream now tracks the native incoming D-STAR frame
sequence (21 positions) or DMR burst/subframe sequence (18 positions). A
forward gap advances the outgoing timeline, rather than renumbering surviving
frames as contiguous. Late or duplicate packets within the unambiguous
window are discarded before codec conversion. Gaps of half a cycle or longer
are ambiguous without a larger sequence counter; this implementation does not
promise recovery after such a gap. No jitter buffer or packet-loss concealment
was added; missing audio stays missing.

The DMR MMDVM egress cache now requires an active matching stream, and a
complete ordered subframe 1/2/3 triplet with a common burst ID. A new header or
terminator invalidates partial voice data. Incomplete bursts are discarded
rather than reusing stale voice from the previous burst. This safety guard
also applies to the ordinary hardware-mode MMDVM output path; native sequence
tracking is software-mode only.

Regression coverage: the existing 1,248-frame all-module codec/packet tests,
loss/duplicate/late/wrap cases in actual CPacketStream and MMDVM cache objects,
and isolated real UDP traffic between local DExtra and MMDVM client fixtures.
The UDP test checks both directions, header/voice/end ordering, incomplete
DMR output burst rejection, preserved D-STAR positions when a DMR burst is
missing, and isolation from other connected modules. Its synthetic payloads
test protocol routing, not speech fidelity or RF interoperability. Ordinary
hardware-mode listener builds remain independently tested.

Further work: larger sequence gaps and timeout recovery, malformed and
out-of-order inputs across other protocols, independent hotspot/radio
interoperability, realistic real-time timing, ARM64, security review
(including MMDVM authentication and stream ownership), codec licensing,
terminal-mode and installer/dashboard changes. No production deployments,
service restarts, or changes to main are part of this checkpoint.

## Development checkpoint 3 — stream lifecycle and input validation

Protocol stream caches now require the source IP **and UDP port** for header,
voice and end lookup; all header call sites pass their actual endpoint.
Explicit endings remove every local cached reference before the module is
released, and timeout iteration no longer skips adjacent streams when erasing
entries. Software-mode stream closure clears codec/owner state under the
existing client and stream locks. The ordinary hardware-mode codec release
continues to use its existing thread-join path.

For local DExtra and MMDVM streams in software mode, a missing terminator
causes the existing 1.6-second inactivity timeout to enqueue an explicit end
marker (no synthesized voice), release the module, and allow a fresh header
with the same stream ID. This behavior is deliberately not extended to XLX
peers or other protocol-specific endings in this checkpoint. Ambiguous long
gaps are still discarded; recovery is by timeout and a fresh stream rather
than speculative audio reconstruction.

DExtra input validates the header control byte, voice positions 0–20,
terminator positions 0–20 with the end flag, and nonzero stream IDs. The
end flag is stripped from the D-STAR sequence index before routing.
MMDVM rejects invalid voice burst indices and zero internal stream IDs.
Both parsers decode the existing little-endian 16-bit internal stream
identifier without unaligned integer pointer casts. The legacy MMDVM
32-bit wire identifier is still reduced to the low 16 bits; collision-free
full-width stream identity is not yet implemented.

Observed results (2026-12-23, x86-64):
- 256 flag values for each voice parser and the DExtra terminator parser,
  lengths 0–64, zero IDs and terminator index normalization tested in C++.
- Existing 1,248-frame bidirectional concurrent stream regression passed.
- All 26 modules passed live, isolated DExtra/MMDVM UDP routing in both
  directions with no observed cross-module traffic. Wrong-endpoint headers,
  frames and terminators, repeated headers, malformed flags and truncated
  datagrams were exercised. Two adjacent DExtra streams and one MMDVM stream
  recovered after missing terminators and reopened with the same IDs; an
  ambiguous long gap was discarded. Reuse of the same UDP endpoint and
  stream ID across protocols did not permit a stale DExtra terminator to
  close the active MMDVM stream.
- Ordinary hardware-mode DMR-only and combined D-STAR/DMR listener
  regressions passed. Other protocol header changes are compile-tested,
  not independently network-tested.

These are endpoint/lifecycle checks, not cryptographic authentication.
The legacy MMDVM password challenge verification, wider security audit,
D-STAR header CRC policy (some existing paths emit zero CRC), full-width
DMR stream identity, independent hardware interoperability, ARM64,
terminal mode and distribution/installation gates remain open. The code
continues to use the pinned codec; no production configuration was accessed.

## Development checkpoint 4 — module selection and admission control

The experimental executable supports **startup settings without recompiling**:

| Environment variable | Default | Accepted values |
|---|---|---|
| `XLXD_SOFTWARE_AMBE_MODULES` | `ALL` | `ALL`, `NONE`, or unique uppercase module letters such as `ABE` |
| `XLXD_SOFTWARE_AMBE_MAX_STREAMS` | compiled module count (26 by default) | decimal integer from 0 through compiled module count |

For example, a small reflector can enable A, B and E with at most two active
software conversions. Configure these environment variables in its service
environment, then restart **only the experimental service** during a maintenance
window. Invalid settings prevent startup rather than silently enabling conversion.
No existing service files are changed by this checkpoint.

```sh
XLXD_SOFTWARE_AMBE_MODULES=ABE XLXD_SOFTWARE_AMBE_MAX_STREAMS=2 \
  ./xlxd-software XLX999 127.0.0.1 127.0.0.1
```

The admission decision applies for the entire stream, including its header,
voice and terminator. Disabled or capacity-limited local transmissions still
route to their native codec family. They never send an unconverted alternate
codec payload, and a stream that started native-only is not promoted midway
through the call. A fresh stream can acquire a freed slot. The lease is
released on stream close (including timeout), allocation failure or destruction.
A native-only stream is withheld conservatively from XLX interlink, because
revision-2 peers expect both formats; a peer stream already carrying both formats
does not consume a local conversion slot. Other same-codec protocols are mapped
by codec family; only DExtra and MMDVM have live regression coverage.

The XML report has a SoftwareAmbe element with enabled/active bitmasks
(bit 0=A), limit, active count, high-water mark and counts of disabled and
capacity-denied admissions. These are backend telemetry, not a dashboard
control or CPU-adaptive overload mechanism. The cap is the operator's
resource ceiling; selecting a suitable cap still requires benchmarking.
Allocation failure falls back to native-only before forwarding a header.

The test target `test-load` runs the existing correctness regression and then
a paced 20 ms per-frame load test on actual stream objects at 1, 5, 10, 15,
20 and 26 simultaneous modules (mixed direction, 5 seconds per level, 30
seconds at 26). It reports completion count, deadline misses, maximum
scheduled-to-completion latency, mean process CPU core equivalents and
peak process RSS. This is not a full network benchmark or a guarantee of
real-time performance on any specific machine. Do not read processed frame
count as proof that every frame met its deadline.

Runtime dashboard editing, persistent configuration UI, CPU/RAM dashboard
telemetry, automatic adaptive overload control, longer network soak testing,
ARM64 performance and physical radio interoperability remain future work.
Main and deployed reflectors are not changed.

### Observed checkpoint 4 results (2026-12-24)

The x86-64 correctness tests, all 26 module UDP routing regressions, the
ordinary hardware listener builds, and a separate UDP run with modules AB
enabled and limit 1 passed. A converted; B stayed native DMR while A held the
slot; C stayed native D-STAR with no cross-mode header or voice; B converted
on the next call after A released the slot. Invalid settings and all-off
were exercised in the policy unit test.

Two paced runs processed 51,750 frames each, including 39,000 frames at 26
modules for 30 seconds each, without a crash or missing in-process output.
The first 26-module run had 38 completion deadline misses (max 70.5 ms);
the repeated run had 181 (max 86.5 ms). The latter averaged approximately
0.55 CPU-core equivalents with process peak RSS 6,872 KiB. It was run without
the local builds and UDP tests concurrently, but the host remains shared.
These observations establish concurrency and successful processing, **not**
guaranteed 20 ms real-time deadlines, full-reflector resource usage, or
26 simultaneous over-the-air conversations. An operator should set a cap
appropriate to their hardware until longer network and target-device tests
establish headroom. No deadline-aware adaptive scheduling is claimed.
