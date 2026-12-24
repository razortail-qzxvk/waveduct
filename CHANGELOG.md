# Changelog

All notable changes to `waveduct` will be documented in this file.

The project adheres to Semantic Versioning. Prior to `1.0.0`, minor version increments (`0.x.0`) may introduce breaking API changes to preserve architectural purity.

## [0.2.0] - 2026-12-24

Major pre-`1.0` architectural upgrade from the `v0.1` single-core `frontier` stepper to the three-dimensional (Node / Thread / Super) domain-typed `Board` kernel. The finalized `v0.1` series (`0.1.2`) remains available on the `v0.1` branch.

### Added

- **Standalone Hardware Register Substrates (`shift_register`, `triple_buffer`)**:
  - Independently importable C++26 module `shift_register` (`ShiftRegister<Slot, Policy, Cap, Trap>`): divisionless `[0, 2*Cap)` mirrored-cursor SPSC FIFO latch (with 1-byte flip-flop specialization for `Cap == 1`) and three memory-order/alignment policies (`single_thread`, `same_core` via `atomic_signal_fence` with zero hardware bus barriers, and `cross_core` via `acquire`/`release` with 128-byte cache-line isolation).
  - Independently importable C++26 module `triple_buffer` (`TripleBuffer<Slot, Policy, Trap>`): wait-free O(1) 3-slot SPSC latest-overwrite mailbox breaking upstream backpressure (`can_push() == true`) for fast-producer to slow-consumer sampling.
- **Domain-Typed Ducts & Polarized Domain Transitions (`waveduct:then`, `waveduct:route`, `waveduct:when`, `waveduct:to`)**:
  - `Domain<DomainDesc{.core, .thread, .notify}, LaneId>` and `Domain::lane<Id>` execution tags embedded directly into channel signatures `std::type_identity<Domain(Args...)>`.
  - Compile-time SESE domain conservation enforced across `then`, `route`, and `when`, with `to<Dest, Cap | ShiftRegister | TripleBuffer>()` as the sole domain-crossing construct (including zero-byte identity evaporation when `SrcDomain == DestDomain`).
  - `match(selector, subs...)` pattern-matching routing over `std::variant` outputs.
  - Intra-domain `yield()` unified into `waveduct:to` as a non-evaporating 1-slot `single_thread` `ToFrame` with reverse-topological micro-step draining.
- **Super-Dimension `Board`, Capability Certificates & Multi-Lane Quota Multiplexing (`waveduct:super`, `waveduct:eval`)**:
  - `MakeSucc` prvalue factory materialization (`make_board<InDuct>(graph)`) with zero-byte monochrome synchronous fast paths (`!is_async`) and 1-byte async SESE single-wave locks (`RouteState`, `WhenState`) paired with `LocalReady` readiness probing.
  - Compile-time post-order DAG DFS (`ExtractUriSet`) generating zero-storage `Uri` accessors and static register byte accounting (`root_bytes`, `register_payload_bytes`, `register_total_bytes`, `register_overhead_bytes`).
  - Bijective move-only domain capability tokens (`RWHeadCert` via `board.bind_certs<Ds...>()`), `consteval`-only `all_to_frame_refs()` for compile-time multithreaded chaos model checking, and same-thread multi-lane quota scheduler `RWHead` (`make_rw_head<Quotas...>(certs...)`).
  - Mandatory link-time fault callback `extern "C" void waveduct_trap_hook(TrapReason) noexcept` paired with `consteval` diagnostic sentinels (`waveduct:extra`).
- **Documentation**: Rewrite `docs/concurrency-model.md` for the three-dimensional `Board` model (including Kahn Process Network vs. `TripleBuffer` boundaries) and add `docs/known-limitations.md` covering out-of-band state coupling, `RWHead` pulse-admission boundaries, and `JoinSlot` reference lifetimes.

### Removed

- Retire `v0.1` `frontier` / `frontier_for`, `admit` / `commit` endpoint nodes, `max_frontier_v`, and `std::optional`-backed `fork_storage` on `master` in favor of `Board`, `RWHeadCert`, `RWHead`, and discriminator-free `union` `DuctSlot` storage.

## [0.1.1] - 2026-12-17

### Fixed

- **Lifecycle Hygiene (`waveduct:when`)**: Extract branch outputs into a stack tuple and reset both `fork_ctx` and all `join_slots` immediately upon `when_frame` confluence prior to invoking `downstream` (`join_arrive`), eliminating idle cross-wave payload retention and ensuring safe tail-reentrant `push(board, ...)` inside `commit` callbacks (verified via `consteval` formal proof and ASan/UBSan tests).
- **Citation & Build Presets**: Use the base SPDX enum identifier `Apache-2.0` paired with `license-url` in `CITATION.cff` for strict CFF 1.2.0 / Zenodo DOI schema compatibility (full repository license remains `Apache-2.0 WITH LLVM-exception`), and add matching generic `buildPresets` and `testPresets` entries (`release`, `asan`, `freestanding-flags`) in `CMakePresets.json`.

### Documentation

- Clarify `CMAKE_CXX_STANDARD >= 26` and `CMAKE_CXX_MODULE_STD ON` prerequisites in downstream CMake `add_subdirectory` snippets (`README.md`, `README.zh-CN.md`).

## [0.1.0] - 2026-12-16

### Added

- **Core Dual-Construction Engine (`waveduct:core`)**: Forward `chain` (`operator|`) and backward `materialize` passes over aggregate `product_box` containers, preserving C++17 guaranteed copy elision for immovable state frames (`when_frame`, `route_frame`).
- **Compile-Time Frontier Capacity Theorem**: Exact static deduction of peak wavefront capacity `max_frontier_v<Graph>` (`+` across `when` branches, `max` across `route` branches, identity through `then` and `yield`).
- **SESE Topology Primitives**:
  - `then` (`waveduct:then`): Linear causal transformation with void-return unit elimination.
  - `when` (`waveduct:when`): Unified 1-to-N-to-1 diamond fork-join and multi-source confluence without heap allocation or reference counting, supporting move-only payloads via `const T&` fork borrowing.
  - `route` (`waveduct:route`): Exclusive 1-of-N conditional routing with read-only selector borrowing, move-only payload passthrough, and compile-time homogeneous exit verification.
  - `admit` / `commit` / `eval` (`waveduct:endpoints`): Left/right boundary adapters and `constexpr`/`consteval`-capable closed-loop evaluators.
- **Deterministic Wavefront Stepping (`waveduct:frontier`, `waveduct:yield`)**:
  - Fixed-capacity stack-resident host runway `frontier<Capacity>` and `frontier_for<Graphs...>`.
  - Zero-byte compile-time evaporation of `yield()` when materialized without a `frontier` host (`Ctx == unbound`).
  - Stepping policies (`fifo_policy`, `lifo_policy`, and SplitMix64 `seed_policy` for bit-exact reproducible chaos interleaving) and drivers (`step_n`, `step_phase`, `drain`).
- **Verification & Tooling**: Compile-time `consteval` self-test suite, deterministic simulation examples, CMake 4.5+ C++26 module build configuration, and GitHub Actions CI.
