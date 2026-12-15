# Software AMBE edition — experimental

Goal: bidirectional D-STAR AMBE 3600x2400 and DMR AMBE+2 3600x2450 conversion on CPU without USB vocoders or AMBED hardware. Preserve main and existing hardware mode.

Candidate: https://github.com/arancormonk/mbelib-neo (verify and pin a revision with both encoders); alternative DMR codec: https://github.com/MW0MWZ/OpenDMR. Review component licenses, patent status and distribution rights before bundling or releasing binaries.

Architecture: inspect XLXD transcoder interface; implement optional local software backend with per-stream encoder and decoder state, 160-sample 8 kHz PCM frames, explicit bit packing and FEC, bounded queues and stream cleanup. Preserve existing network protocols, module routing, identity, access controls and hardware backend. Fail closed on codec errors; never silently substitute invalid frames. No external listener by default.

Validation gates: build pinned dependencies on x86-64 and ARM64; known-vector and frame packing tests; speech quality and real-time benchmarks; concurrent module isolation; packet loss and malformed frame tests; hardware interoperability on private reflector before public deployment. Add installer backend selection and dashboard metrics after core tests pass. No production migration or service restart authorized by this design commit.

Status: design only. No codec integration, compilation, or interoperability testing completed.
