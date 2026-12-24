# waveduct

**English** | [简体中文](README.zh-CN.md)

[![CI](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml/badge.svg)](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/github/1499178868.svg)](https://doi.org/10.5281/zenodo.25315247)
[![License](https://img.shields.io/badge/License-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)
[![Standard](https://img.shields.io/badge/C%2B%2B-26%20Modules-00599C.svg)](#toolchain-baseline--build)

`waveduct` is a C++26 module library that materializes **Single-Entry Single-Exit (SESE) causal dataflow graphs** into zero-allocation, address-stable **"static software circuit boards"**, paired with an optional stack-resident wavefront stepper (`frontier`) for soft real-time slicing and deterministic chaos simulation.

Inspired by exploration around WG21 P2300 (`std::execution`), `waveduct` serves a deliberately narrower problem domain. Mainstream general-purpose execution frameworks address server, HPC, and GPU workloads where dynamic dispatch, exception propagation, and runtime cancellation tokens are essential requirements. `waveduct` targets industrial control and high-reliability embedded software—where worst-case execution time (WCET), zero heap usage, fixed memory topology, and bit-exact host-to-target simulation isomorphism take precedence over dynamic generality.

---

## Engineering Contracts & Non-Goals

To achieve compile-time and cycle-level determinism, `waveduct` enforces strict architectural contracts:

- **Driven by Industrial Control Practice**: Evolution is guided by concrete bare-metal, RTOS, and heterogeneous control workloads rather than general-purpose feature requests.
- **Static Topology Contract**: Graph topology is welded at compile time via forward `chain` (`|`) and backward `materialize` passes. Runtime addition, removal, or rewiring of nodes is intentionally unsupported.
- **Residency & Single-Wave Contract**: Materialized state frames (`when_frame`, `route_frame`) are non-movable and pinned in static or stack memory via C++17 guaranteed copy elision. A materialized board obeys a strict **single-wave-in-flight** invariant (a wave must drain completely before pushing the next wave). Closed admission sources (`admit`) have one-shot move semantics; resident multi-tick reuse must materialize an open-entry circuit (`unbound` entry) and feed payloads per tick via `push(board, args...)`.
- **Concurrency vs. Parallelism Boundary**: Core primitives focus on single-core zero-overhead depth-first passthrough and cooperative wavefront interleaving—containing **zero atomic instructions and zero locks by default**. Cross-thread, ISR/DMA, and heterogeneous multi-core (AMP) links must enter and leave through explicit physical boundary nodes without imposing hidden synchronization taxes on the core graph.
- **Exception, Trap & Toolchain Baseline**: Targeting embedded conventions where `-fno-exceptions` and `-fno-rtti` are standard, core state frames provide no exception-unwinding rollback machinery and pull in zero `<cstdlib>` `std::abort()` dependencies. Contract violations (`trap_reason`) surface at compile time during `consteval` proofs, and at runtime invoke a mandatory user-defined `extern "C" void waveduct_trap_hook(waveduct::trap_reason) noexcept` before executing `__builtin_trap()`. `waveduct` tracks a modern LLVM baseline: **CMake 4.5+**, **Clang/LLVM 23+ C++26 Modules**, and **`import std;`** (isomorphic across host `llvm-mingw` UCRT and embedded Arm Toolchain for Embedded / ATfE 23.1 + `llvm-libc`).
- **Pre-`v1.0` API Freedom**: Until the architecture completes full closed-loop field validation across bare-metal, RTOS, and heterogeneous AMP targets for `v1.0.0`, full freedom is retained to refactor public APIs for model purity.

---

## Quick Preview

```cpp
import std;
import waveduct;

// Mandatory board-level fault hook required at link time for runtime builds.
extern "C" void waveduct_trap_hook(waveduct::trap_reason) noexcept {}

consteval bool verify_circuit() {
  using namespace waveduct;

  // 1-to-N-to-1 diamond SESE circuit with move-only payload and cooperative yield points.
  auto make_circuit = [] {
    return admit(std::make_unique<int>(10)) |
           when(yield() | then([](const std::unique_ptr<int>& p) { return std::make_unique<int>(*p * 2); }),
                yield() | then([](const std::unique_ptr<int>& p) { return *p + 12; })) |
           route([](const std::unique_ptr<int>& a, int b) { return (*a + b >= 30) ? 0 : 1; },
                 then([](std::unique_ptr<int> a, int b) { return *a + b + 10; }),
                 then([](std::unique_ptr<int> a, int b) { return *a + b; }));
  };

  // Peak wavefront capacity W_max deduced at compile time: when(1, 1) -> 2, route -> max(2)
  static_assert(max_frontier_v<decltype(make_circuit())> == 2);

  // (1) Direct evaluation: `yield()` evaporates to 0 bytes at compile time.
  if (eval(make_circuit()) != 42) return false;

  // (2) Seeded wavefront interleaving: deterministic chaos scheduling on a fixed stack runway.
  return eval(make_circuit(), seed_policy{2026}) == 42;
}

static_assert(verify_circuit());
```

---

## Core Primitives & Verified Properties

| Construct | Role | Physical & Type Guarantees |
| :--- | :--- | :--- |
| `a \| b` (`chain`) | Sequential morphism composition | Open subgraphs obey associativity `(a \| b) \| c == a \| (b \| c)` |
| `then(fn)` | Linear causal transformation | Automatic `void` return unit elimination; preserves `T&` for zero-copy workspace threading; `[[no_unique_address]]` layout |
| `when(b0, b1, ...)` | SESE parallel fork-join & confluence | Unifies 1-to-N-to-1 diamond broadcast (`const T&` borrow, `0` `shared_ptr`) and multi-source join; $W_{\max} = \sum W_i$ |
| `route(sel, b0, ...)` | SESE 1-of-N exclusive dispatch | Read-only selector borrow + move-only ownership passthrough; compile-time homogeneous exit check; $W_{\max} = \max W_i$ |
| `yield()` | Wavefront suspension handoff | **0-byte compile-time evaporation** without a host; inline `yield_slot` (`T&` stored as single pointer, `4 * sizeof(void*)` value size fuse) when bound to a `frontier` |
| `frontier_for<G...>` | Fixed-capacity stack runway | `std::array<frontier_task, W_max>` (`0` heap); driven via `step_n`, `step_phase`, or `drain` with `fifo_policy`, `lifo_policy`, or SplitMix64 `seed_policy` |
| `admit` / `commit` / `eval` | Host $\leftrightarrow$ dataflow boundaries | Full `constexpr` / `consteval` evaluation for compile-time formal proofs |

---

## Repository Layout

- [`src/`](src/): Pure C++26 module interface (`waveduct`) and partitions (`:core`, `:frontier`, `:endpoints`, `:then`, `:when`, `:route`, `:yield`).
- [`tests/self_test.cpp`](tests/self_test.cpp): `consteval` static proof suite paired with runtime execution for ASan/UBSan and `-fno-exceptions` verification.
- [`examples/`](examples/): Deterministic seed interleaving trace ([`seed_interleaving.cpp`](examples/seed_interleaving.cpp)) and soft real-time multi-wave board reuse ([`reusable_board.cpp`](examples/reusable_board.cpp)).
- [`docs/concurrency-model.md`](docs/concurrency-model.md): Architectural notes on dual sequential/causal models, compile-time dual wiring, and wavefront stepping mechanics.

---

## Toolchain Baseline & Build

### Prerequisites
- **CMake** `>= 4.5` (native `CMAKE_CXX_MODULE_STD` support)
- **Ninja** `>= 1.11`
- **Clang / LLVM** `>= 23` with `libc++` module support (e.g., [`llvm-mingw`](https://github.com/mstorsjo/llvm-mingw) UCRT x86_64 on Windows, upstream LLVM 23+, or ATfE 23.1 for embedded cross-builds)

### Build & Test (Windows `llvm-mingw` Preset)

```powershell
$env:LLVM_MINGW_ROOT = "C:/path/to/llvm-mingw-ucrt-x86_64"

cmake --preset llvm-mingw-release
cmake --build --preset llvm-mingw-release
ctest --preset llvm-mingw-release
```

Additional presets are provided in [`CMakePresets.json`](CMakePresets.json) for AddressSanitizer + UndefinedBehaviorSanitizer (`llvm-mingw-asan`) and exception/RTTI-free builds (`llvm-mingw-no-exceptions`), alongside generic `release`, `asan`, and `freestanding-flags` presets when `clang++` is already on `PATH`.

### Downstream CMake Integration

```cmake
# Host project requires CMAKE_CXX_STANDARD >= 26 and CMAKE_CXX_MODULE_STD ON
add_subdirectory(waveduct)
target_link_libraries(your_target PRIVATE waveduct::waveduct)
```

---

## License

Licensed under the **Apache License, Version 2.0 with LLVM Exceptions** (`Apache-2.0 WITH LLVM-exception`). See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE) for details.
