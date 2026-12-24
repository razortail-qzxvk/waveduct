# Changelog

All notable changes to `waveduct` will be documented in this file.

The project adheres to Semantic Versioning. Prior to `1.0.0`, minor version increments (`0.x.0`) may introduce breaking API changes to preserve architectural purity.

## [0.1.2] - 2026-12-24

### Changed

- **Three-Tier Safety Trap (`waveduct:core`, `waveduct:frontier`, `waveduct:route`)**: Replace `<cstdlib>` `std::abort()` calls with a freestanding-friendly contract trap (`trap_reason`):
  1. `consteval` contexts invoke an undefined non-constexpr sentinel `consteval_trap_triggered(reason)` so compile-time proofs surface the exact violation code in compiler diagnostics.
  2. Runtime builds invoke a mandatory board-level C hook `extern "C" void waveduct_trap_hook(trap_reason) noexcept` (left undefined by the library so firmware/applications must explicitly own fault shutdown), followed by an optional lock-free diagnostic handler (`set_trap_handler` / `get_trap_handler`), and terminate unconditionally via `__builtin_trap()`.

### Added

- **Zero-Copy Reference Passthrough (`waveduct:core`, `waveduct:then`, `waveduct:when`, `waveduct:endpoints`, `waveduct:yield`)**: Preserve lvalue references (`U&` / `const U&`) through `then_map_sig` and unify `slot_arg_box` across `yield_slot`, `when` `join_slot`, and `eval_runner`, enabling large non-copyable/immovable workspaces to traverse wavefront suspension and confluence points as single pointers (`sizeof(void*)`).
- **Compile-Time `yield_slot` Payload Size Fuse (`waveduct:yield`)**: Enforce `max_yield_slot_bytes` (`4 * sizeof(void*)`: 16 B on 32-bit MCUs, 32 B on 64-bit hosts) during signature deduction to prevent accidental static RAM bloat when parking large structs by value across `yield()`, with explicit per-type opt-in via `allow_large_yield_v<T>`.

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
