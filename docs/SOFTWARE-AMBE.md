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
