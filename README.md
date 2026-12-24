# waveduct

**English** | [简体中文](README.zh-CN.md)

[![CI](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml/badge.svg)](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/github/1499178868.svg)](https://doi.org/10.5281/zenodo.25315247)
[![License](https://img.shields.io/badge/License-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)
[![Standard](https://img.shields.io/badge/C%2B%2B-26%20Modules-00599C.svg)](#toolchain-baseline--build)

`waveduct` is a C++26 module library that materializes **domain-typed Single-Entry Single-Exit (SESE) causal dataflow graphs** into zero-allocation, address-stable **"static software circuit boards"** (`Board`), backed by topology-deduced hardware SPSC registers (`ShiftRegister`, `TripleBuffer`), linear domain capability tokens (`RWHeadCert`), and cooperative multi-lane quota multiplexers (`RWHead`).

Inspired by exploration around WG21 P2300 (`std::execution`), `waveduct` targets a deliberately narrower engineering domain: bare-metal control loops, RTOS firmware, and heterogeneous multi-core (AMP/SMP) embedded systems—where worst-case execution time (WCET), zero heap usage, explicit hardware synchronization costs, and `consteval` multithreaded chaos verification take precedence over runtime dynamic generality.

> **Branch Note**: `master` tracks the `v0.2+` domain-typed `Board` architecture. The finalized `v0.1.x` single-core `frontier` stepper kernel (supporting non-trivially-destructible payloads across `when`/`yield`) is archived on the [`v0.1`](https://github.com/razortail-qzxvk/waveduct/tree/v0.1) branch (`v0.1.2`).

---

## Engineering Contracts & Non-Goals

To guarantee compile-time and cycle-level determinism, `waveduct` enforces strict architectural contracts:

- **Driven by Industrial Control Practice**: Evolution is guided by real bare-metal, RTOS, and heterogeneous control workloads rather than general-purpose feature wishlists.
- **Static Topology & SESE Domain Conservation**: Graph topology and execution domains (`std::type_identity<Domain(Args...)>`) are welded at compile time. `then`, `route`, and `when` strictly conserve `Domain` across SESE entry and exit; **`to` is the sole domain-crossing primitive**. Runtime graph mutation is intentionally unsupported.
- **Zero-Move Residency & Explicit Register Policies**: `Board`, `WhenFrame`, `RouteFrame`, `ShiftRegister`, and `TripleBuffer` are non-movable and constructed in-place via C++17 guaranteed copy elision. Monochrome synchronous subgraphs compile down to direct calls with **zero atomic instructions and zero state bytes**; cross-domain `to` edges automatically deduce `single_thread` (non-atomic), `same_core` (`relaxed` + `atomic_signal_fence`, zero hardware bus barriers), or `cross_core` (`acquire`/`release` + 128-byte cache-line isolation).
- **Kahn Backpressure vs. Overwrite Sampling**: `to<Dest, Cap>()` (`ShiftRegister`) enforces lossless Kahn Process Network backpressure paired with a 1-byte single-wave lock on enclosing async SESE regions. `to<Dest, TripleBuffer>()` explicitly exits Kahn semantics to provide wait-free latest-value overwrite for fast-producer $\gg$ slow-consumer sampling.
- **Exception, Trap & Toolchain Baseline**: Built for `-fno-exceptions` and `-fno-rtti` environments with zero `<cstdlib>` `std::abort()` dependency. Contract violations (`TrapReason`) fail at compile time in `consteval` proofs, and at runtime invoke a mandatory user-defined `extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept` before executing `__builtin_trap()`. Baseline: **CMake 4.5+**, **Clang/LLVM 23+ C++26 Modules**, and **`import std;`**.
- **Pre-`v1.0` API Freedom**: Full freedom is retained prior to `v1.0.0` to refactor public APIs for architectural purity as field validation progresses across bare-metal, RTOS, and AMP targets.

---

## Quick Preview

```cpp
import std;
import waveduct;

// Mandatory link-time fault hook for runtime builds.
extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept {}

using Isr50k   = waveduct::Domain<{.core = 0, .thread = 1}>;
using MainLoop = waveduct::Domain<{.core = 0, .thread = 0}>;
using DspCore1 = waveduct::Domain<{.core = 1}>;

consteval bool verify_heterogeneous_board() {
  using namespace waveduct;

  int out = 0;
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop, 2>() |
      when(to<DspCore1>() | then([](int x) { return x * 3; }) | to<MainLoop>(),
           yield()        | then([](int x) { return x + 2; })) |
      route([](int a, int b) { return (a > b) ? 0 : 1; },
            then([](int a, int b) { return a + b; }),
            then([](int, int) { return -1; })) |
      to<Isr50k>() |
      then([&](int cmd) { out = cmd; }));

  // Exact compile-time accounting of active domains and materialized cut registers.
  static_assert(decltype(board)::domain_count == 3);
  static_assert(decltype(board)::to_node_count == 5);

  // Bijective move-only capability tokens per domain.
  auto [isr_cert, main_cert, dsp_cert] = board.bind_certs<Isr50k, MainLoop, DspCore1>();
  isr_cert.admit(10); // (10 * 3) + (10 + 2) = 42

  while (main_cert.conduct() + dsp_cert.conduct() + isr_cert.conduct() > 0) {}
  return out == 42;
}

static_assert(verify_heterogeneous_board());
```

---

## Core Primitives & Physical Guarantees

| Construct | Role | Physical & Type Guarantees |
| :--- | :--- | :--- |
| `Domain<Desc, LaneId>` | Execution topology tag | Encodes `.core`, `.thread`, optional `.notify` doorbell, and `Domain::lane<Id>` |
| `a \| b` (`chain`) | Left-associated composition | `(a \| b) \| c` and `a \| (b \| c)` normalize to identical C++ types |
| `then(fn)` | Linear causal morphism | Conserves `Domain`; `void` unit elimination; preserves `T&` |
| `when(b0, b1, ...)` | SESE parallel fork-join | Conserves `Domain`; `const T&` borrow; `0 B` state when sync, `1 B` `pending` when async |
| `route` / `match` | SESE 1-of-N exclusive dispatch | Conserves `Domain`; homogeneous exit check; `std::variant` unpacking via `match`; `0 B` sync / `1 B` `busy` async |
| `to<Dest, Cap>()` | Kahn FIFO domain transition | Backed by `ShiftRegister` (`default_cap = 4`); **0-byte evaporation** when `Src == Dest`; deduces `single_thread` / `same_core` / `cross_core` |
| `to<Dest, TripleBuffer>()` | Latest-overwrite transition | Wait-free O(1) 3-slot mailbox; breaks upstream backpressure (`can_push() == true`); **exits Kahn semantics** |
| `yield()` | Intra-domain micro-step cut | Non-evaporating 1-slot `single_thread` `ToFrame` (`0` atomics); reverse-topological draining |
| `make_board` / `RWHeadCert` | Immovable board & capabilities | Compile-time post-order DAG DFS `Uri` extraction; bijective `bind_certs<Ds...>()` |
| `make_rw_head<Quotas...>` | Same-thread lane multiplexer | Exact compile-time LCM strides; work-conserving cooldowns across same-thread non-entry lanes |
| `eval<Domain>(g, args...)` | Monochrome direct evaluator | Statically restricted to cut-free graphs (`!has_cut`); full `constexpr` / `consteval` support |

`shift_register` (`ShiftRegister`) and `triple_buffer` (`TripleBuffer`) are also exported as **standalone zero-dependency C++26 modules** (`import shift_register;`, `import triple_buffer;`) usable independently of the dataflow graph engine.

---

## Repository Layout

- [`src/`](src/): Standalone register modules ([`shift_register.cppm`](src/shift_register.cppm), [`triple_buffer.cppm`](src/triple_buffer.cppm)) and `waveduct` module partitions (`:extra`, `:then`, `:route`, `:when`, `:to`, `:eval`, `:super`).
- [`tests/`](tests/): Standalone register proof suite ([`standalone_registers_test.cpp`](tests/standalone_registers_test.cpp)) and full `consteval` + runtime multithreaded/sanitizer self-test ([`self_test.cpp`](tests/self_test.cpp)).
- [`examples/`](examples/): Heterogeneous ISR/MainLoop/DSP doorbell pipeline with `ShiftRegister` + `TripleBuffer` ([`heterogeneous_board.cpp`](examples/heterogeneous_board.cpp)) and single-core `RWHead` quota micro-stepping ([`quota_micro_stepping.cpp`](examples/quota_micro_stepping.cpp)).
- [`docs/concurrency-model.md`](docs/concurrency-model.md): Architectural notes on the Node/Thread/Super dimensions, hardware register deduction, and Kahn vs. `TripleBuffer` boundaries.
- [`docs/known-limitations.md`](docs/known-limitations.md): Important boundaries on out-of-band state coupling ("unauthorized cross-wiring"), passive `Board` vs. active `RWHead` admission, and `JoinSlot` reference lifetimes.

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
# Exposes `import waveduct;`, `import shift_register;`, and `import triple_buffer;`
```

---

## License

Licensed under the **Apache License, Version 2.0 with LLVM Exceptions** (`Apache-2.0 WITH LLVM-exception`). See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE) for details.
