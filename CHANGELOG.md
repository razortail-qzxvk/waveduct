# Changelog

All notable changes to `waveduct` will be documented in this file.

The project adheres to Semantic Versioning. Prior to `1.0.0`, minor version increments (`0.x.0`) may introduce breaking API changes to preserve architectural purity.

## [0.3.3] - 2026-12-30

### Removed

- **Unbundle Opinionated Zephyr Host Wrapper (`<waveduct/zephyr_host.hpp>`)**:
  - Remove `<waveduct/zephyr_host.hpp>` (`namespace waveduct::zephyr`) from the library distribution while retaining the native Zephyr module manifest (`zephyr/module.yml`, `CONFIG_WAVEDUCT`) for pure freestanding upper-half header integration (`<waveduct/waveduct.hpp>`).
  - Keeps `waveduct` strictly focused on the OS-agnostic upper-half dataflow kernel and standalone register/arbiter substrates while lower-half RTOS hosting patterns are battle-tested in production firmware before reintroducing an official host adapter (documented in `docs/known-limitations.md`).

## [0.3.2] - 2026-12-29

### Added

- **Hierarchical `RWHead` Tree Composition (`waveduct:super`, `<waveduct/detail/super.hpp>`)**:
  - Allow `make_rw_head<Arbiter>(units...)` and `RWHead<Arbiter, Units...>` to recursively compose sub-`RWHead` instances alongside leaf `RWHeadCert` tokens sharing the same physical `(core, thread)` coordinate (`ValidRWHead<T>`, `ValidRWHeadUnit<T> = ValidRWHeadCert<T> || ValidRWHead<T>`, and normalized `RWHead::Domain`).
  - Preserves zero-allocation `constinit` residency, move-only linear ownership, associative `ready_count()`, and strict 1-cut-per-`conduct(1)` quantum semantics across arbitrary tree depths while enabling subsystem lane encapsulation, mixed `Quotas` / `Strides` subtrees, and hierarchical fair-queueing (HFQ) group bandwidth inheritance.

## [0.3.1] - 2026-12-28

### Added

- **Zephyr RTOS Host Adapter Enhancements (`<waveduct/zephyr_host.hpp>`, `namespace waveduct::zephyr`)**:
  - `StaticEntryRefFor<Source>` and `make_static_entry_ref(src)`: deduce zero-heap `constinit` `.rodata` entry trampolines that pass small trivially copyable scalars (`<= 2 * sizeof(void*)`) in registers while passing larger payloads (up to `max_register_slot_bytes = 128 B`) as `const T&` to eliminate redundant stack copies in ISRs.
  - `run_paced_worker_loop(bell, async_driver, paced_driver, arm_paced, tick_period_ms, async_burst_budget)` (`PacedLoopStats` & `SemDoorbell::is_stopped()`): dual-track worker loop pairing bounded-burst asynchronous `EntryCert` discharge (`conduct(burst_budget)`) with single-quantum wall-clock `conduct(1)` stepping over self-fed `Worker -> Worker::lane<K>` (`single_thread`) periodic boards.
- **Same-Core Multi-Thread & Dual-Track Verification (`examples/`, `tests/`)**:
  - Add [`examples/same_core_dual_track.cpp`](examples/same_core_dual_track.cpp) demonstrating same-core (`same_core`) multi-stream collapse, non-evaporating `Worker -> Worker::lane<K>` (`single_thread`) self-fed periodic boards with zero spurious self-doorbells, dual-track `RWHead` pacing, monochrome `eval(when(...))` rule reduction, and forward `epoch` O(1) mid-`yield()` cancellation.
  - Restore full `consteval` and runtime parity between `tests/self_test.cpp` (C++26 Modules) and `tests/headers_self_test.cpp` (C++23 Headers), including multi-field `TripleBuffer` SplitMix64 anti-tear chaos proofs, raw `Root*` decoupled token tests, and same-core dual-track `epoch` cancellation proofs.

### Fixed

- **Export Surface Parity (`src/then.cppm`, `include/waveduct/detail/then.hpp`)**:
  - Export `waveduct::EndSink` consistently across both the C++26 module (`waveduct:then`) and C++23 header (`<waveduct/detail/then.hpp>`) tracks to match `materialize` and decoupled `EntryCert` / `RWHeadCert` construction over raw frame roots.
- **Documentation & SMP Host Contract Alignment (`README.md`, `README.zh-CN.md`, `docs/concurrency-model.md`)**:
  - Align `<waveduct/zephyr_host.hpp>` and `zephyr/Kconfig` documentation with the shipped public symbols (`HostedBoard`, `SpinSharedEntry`, `SemDoorbell`, `StaticEntryRef` / `make_static_entry_ref`, `run_worker_loop`, `run_paced_worker_loop`).
  - Document the SMP `same_core` CPU-pinning requirement (`k_thread_cpu_pin` when sharing `.core` across preemptive threads under `CONFIG_SMP=y`) and dual-track `conduct(1)` stride pacing semantics.

## [0.3.0] - 2026-12-28

Dual-track C++26 Modules + GCC 14.3+ C++23 Header-Only / Native Zephyr RTOS Module release, accompanied by orthogonal `EntryCert` / `RWHeadCert` capability decoupling, zero-overhead `constinit`-ready `Board` storage, and the standalone `CooldownArbiter` substrate.

### Added

- **GCC 14.3+ C++23 Header-Only Distribution & Native Zephyr RTOS Module (`include/waveduct/`, `zephyr/`)**:
  - Full 1-to-1 C++23 header-only mirror (`<waveduct/waveduct.hpp>`, `<waveduct/shift_register.hpp>`, `<waveduct/triple_buffer.hpp>`, `<waveduct/cooldown_arbiter.hpp>`) validated under `-std=c++23 -fno-exceptions -fno-rtti -Werror` on GCC 14.3+ (including 32-bit `arm-zephyr-eabi-g++`, 64-bit `riscv64-zephyr-elf-g++`, and `x86_64`) and Clang 23+.
  - Native Zephyr RTOS module integration (`zephyr/module.yml`, `zephyr/Kconfig` `CONFIG_WAVEDUCT` & `CONFIG_WAVEDUCT_DEFAULT_TRAP_HOOK`, `zephyr/CMakeLists.txt`).
  - Opt-in Zephyr RTOS lower-half host adapter (`<waveduct/zephyr_host.hpp>`, `namespace waveduct::zephyr`): `HostedBoard`, interrupt-safe `SpinSharedEntry` (`k_spinlock`), `MutexSharedEntry` (`k_mutex`), ISR-safe `SemDoorbell` (`k_sem`), SMP-pinnable `StaticWorker`, and zero-allocation type-erased handles (`EntryHandle`, `ConductHandle`).
  - CMake `waveduct::headers` interface target (`WAVEDUCT_BUILD_MODULES=OFF` supported on CMake 3.20+), standalone C++23 header proof suite (`tests/headers_self_test.cpp`), and Ubuntu `g++-14` C++23 GitHub Actions CI job.
- **Standalone Cooldown Arbiter Substrate (`cooldown_arbiter`)**:
  - Independently usable C++26 module (`import cooldown_arbiter;`) and C++23 header (`<waveduct/cooldown_arbiter.hpp>`) providing `Strides<S...>` and overflow-checked LCM `Quotas<Q...>` shells with bounded relative cooldown reduction, idle zero-capping, and slow-lane tie-breaking.
- **Node & Evaluation Ergonomics (`waveduct:route`, `waveduct:eval`, `waveduct:to`)**:
  - Chained `match(subs...)` overload directly consuming an upstream single-argument `std::variant` without an intermediate selector projection closure or extra `ThenFrame`.
  - Public `Evaluable<Domain, Graph, Args...>` introspection concept (`waveduct:eval`).
  - Compile-time suppression of `DomainDesc::notify` doorbell callbacks across `single_thread` register transitions (`to` across same-thread lanes and `yield()`), preventing spurious self-wakeup notifications.

### Changed

- **Orthogonal Capability Decoupling & Zero-Overhead `Board` (`waveduct:super`, Breaking)**:
  - Split unified `RWHeadCert` into orthogonal move-only `EntryCert<InDuct, Root>` (pulse admission: `can_admit` / `try_admit` / `admit`) and `RWHeadCert<Root, D>` (cut discharge: `has_ready` / `ready_count` / `conduct` / `conduct_until_quiescent`), both anchored directly to `Root*` so round-trip and self-yielding boards compose freely inside `RWHead`.
  - Remove `bool certs_bound` from `Board` (`sizeof(Board) == Board::root_bytes`), enabling zero-overhead `constinit` static board residency alongside `constexpr` `board.issue_entry()` and `board.issue_rw_head<D>()`.
  - `board.bind_certs<Ds...>()` now verifies a bijection against `Board::RWHeadDomains` (domains owning at least one inbound `ToFrame`) and returns `std::tuple<EntryCert<...>, RWHeadCert<Root, Ds>...>`.
  - `make_rw_head` now accepts an explicit arbiter shell type (`make_rw_head<Quotas<Q...>>(certs...)` or `make_rw_head<Strides<S...>>(certs...)`) instead of raw integer packs.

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
