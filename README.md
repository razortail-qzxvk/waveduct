# waveduct

**English** | [简体中文](README.zh-CN.md)

[![CI](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml/badge.svg)](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/github/1499178868.svg)](https://doi.org/10.5281/zenodo.25315247)
[![License](https://img.shields.io/badge/License-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)
[![C++26 Modules](https://img.shields.io/badge/C%2B%2B26-Modules%20(Clang%2023%2B)-00599C.svg)](#toolchain-baseline--integration)
[![C++23 / Zephyr](https://img.shields.io/badge/C%2B%2B23-Headers%20%2F%20Zephyr%20(GCC%2014.3%2B)-7B42BC.svg)](#toolchain-baseline--integration)

`waveduct` materializes **domain-typed Single-Entry Single-Exit (SESE) causal dataflow graphs** into zero-allocation, address-stable **"static software circuit boards"** (`Board`), backed by topology-deduced hardware SPSC registers (`ShiftRegister`, `TripleBuffer`), orthogonal linear capability tokens (`EntryCert`, `RWHeadCert`), and deterministic multi-lane cooldown arbiters (`CooldownArbiter`, `RWHead`).

Shipped simultaneously on a single unified branch as **C++26 Modules** (`src/*.cppm`, `waveduct::waveduct`) and **Freestanding C++23 Headers / Native Zephyr RTOS Module** (`include/waveduct/*.hpp` + `zephyr/`, `waveduct::headers` / `CONFIG_WAVEDUCT`), `waveduct` targets bare-metal control loops, RTOS firmware, and heterogeneous multi-core (SMP/AMP) embedded systems—where worst-case execution time (WCET), zero heap usage, explicit hardware synchronization costs, and `consteval` multithreaded chaos model checking take precedence over runtime dynamic generality.

> **Branch Note**: `master` tracks the `v0.2+` / `v0.3+` domain-typed GALS `Board` architecture. The finalized `v0.1.x` single-core `frontier` stepper kernel (supporting non-trivially-destructible payloads across `when`/`yield`) is archived on the [`v0.1`](https://github.com/razortail-qzxvk/waveduct/tree/v0.1) branch (`v0.1.2`).

---

## Engineering Contracts & Non-Goals

To guarantee compile-time and cycle-level determinism, `waveduct` enforces strict architectural contracts:

- **Driven by Embedded & Control Practice**: Evolution is guided by real bare-metal, RTOS (Zephyr), and heterogeneous multi-core workloads rather than general-purpose dynamic task wishlists.
- **Static GALS Topology & SESE Domain Conservation**: Graph topology and execution domains (`std::type_identity<Domain(Args...)>`) are fixed at compile time. `then`, `route`, `match`, and `when` strictly conserve `Domain` across SESE entry and exit; **`to` is the sole domain-crossing primitive**. Runtime graph mutation is intentionally unsupported.
- **Zero-Overhead Residency & Topology-Deduced Synchronization**: `Board` (`sizeof(Board) == Board::root_bytes`), `WhenFrame`, `RouteFrame`, `ShiftRegister`, and `TripleBuffer` are non-movable, `constinit`-capable, and constructed in place via C++17 guaranteed copy elision. Cut-free subgraphs compile down to direct synchronous calls (`0` atomics, `0` state bytes); cross-domain `to` edges automatically deduce `single_thread` (non-atomic + compile-time doorbell suppression), `same_core` (`relaxed` + `atomic_signal_fence`, zero hardware bus barriers), or `cross_core` (`acquire`/`release` + `128 B` cache-line isolation).
- **Upper-Half / Lower-Half Split & Orthogonal Capabilities**: The freestanding upper-half kernel issues decoupled move-only `EntryCert<InDuct, Root>` (pulse admission) and `RWHeadCert<Root, D>` (register discharge) tokens with zero OS dependencies. Platform lower-half adapters (such as `<waveduct/zephyr_host.hpp>` for Zephyr RTOS) bind interrupt-safe `SpinSharedEntry` MPSC admission, ISR-safe `SemDoorbell` notifications, zero-allocation `.rodata` `StaticEntryRef` trampolines, and quiescent or dual-track paced worker loops.
- **Bounded Kahn Backpressure vs. Overwrite Sampling**: `to<Dest, Cap>()` (`ShiftRegister`) forms a lossless **Bounded Kahn Process Network** paired with a 1-byte single-wave lock on enclosing async SESE supernodes. `to<Dest, TripleBuffer>()` explicitly exits Kahn semantics for wait-free latest-value overwrite (`Producer Rate >> Consumer Rate`).
- **Exception, Trap & Pre-`v1.0` Baseline**: Built cleanly under `-fno-exceptions -fno-rtti` with zero `<cstdlib>` `std::abort()` dependency. Contract violations (`TrapReason`) fail compilation in `consteval` proofs and invoke a user-supplied `extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept` before trapping at runtime. Full freedom is retained prior to `v1.0.0` to refine public APIs for architectural purity.

---

## Quick Preview

```cpp
// C++26 Modules:   import std; import waveduct;
// C++23 / Zephyr:  #include <waveduct/waveduct.hpp>
import std;
import waveduct;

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

  static_assert(sizeof(board) == decltype(board)::root_bytes);
  static_assert(decltype(board)::domain_count == 3);
  static_assert(decltype(board)::to_node_count == 5);

  // Orthogonal EntryCert + bijective per-domain RWHeadCert tokens:
  auto [isr_entry, isr_cert, main_cert, dsp_cert] =
      board.bind_certs<Isr50k, MainLoop, DspCore1>();
  isr_entry.admit(10); // (10 * 3) + (10 + 2) = 42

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
| `route` / `match` | SESE 1-of-N exclusive dispatch | Conserves `Domain`; homogeneous exit check; `match(subs...)` & `match(sel, subs...)` for `std::variant`; `0 B` sync / `1 B` `busy` async |
| `to<Dest, Cap>()` | Kahn FIFO domain transition | Backed by `ShiftRegister` (`default_cap = 4`); **0-byte evaporation** when `Src == Dest`; deduces `single_thread` / `same_core` / `cross_core` |
| `to<Dest, TripleBuffer>()` | Latest-overwrite transition | Wait-free O(1) 3-slot mailbox; `can_push() == true`; **exits Kahn semantics** |
| `yield()` | Intra-domain micro-step cut | Non-evaporating 1-slot `single_thread` `ToFrame` (`0` atomics, silent doorbell); reverse-topological draining |
| `EntryCert` / `RWHeadCert` | Orthogonal linear capabilities | Zero-overhead `Board` (`constinit`-ready); `issue_entry()`, `issue_rw_head<D>()`, or bijective `bind_certs<Ds...>()` |
| `make_rw_head<Arbiter>` | Same-thread lane multiplexer | Driven by `Quotas<Q...>` or `Strides<S...>` (`CooldownArbiter`); supports recursive sub-`RWHead` tree composition (`ValidRWHeadUnit`) |
| `eval<Domain>(g, args...)` | Monochrome direct evaluator | Constrained by `Evaluable` (`!has_cut`); full `constexpr` / `consteval` support |
| `waveduct::zephyr` | Zephyr RTOS host lower half | Opt-in `<waveduct/zephyr_host.hpp>`: `HostedBoard`, `SpinSharedEntry`, `SemDoorbell`, `StaticEntryRef` / `make_static_entry_ref`, `run_worker_loop` & `run_paced_worker_loop` |

`shift_register` (`ShiftRegister`), `triple_buffer` (`TripleBuffer`), and `cooldown_arbiter` (`Strides` / `Quotas`) are also exported as **standalone zero-graph-dependency building blocks** via C++26 `import` or `<waveduct/{shift_register,triple_buffer,cooldown_arbiter}.hpp>`.

---

## Repository Layout

- [`zephyr/`](zephyr/): Native Zephyr RTOS module manifest ([`module.yml`](zephyr/module.yml)), [`Kconfig`](zephyr/Kconfig) (`CONFIG_WAVEDUCT`), and [`CMakeLists.txt`](zephyr/CMakeLists.txt).
- [`include/waveduct/`](include/waveduct/): GCC 14.3+ / Clang C++23 header-only distribution ([`waveduct.hpp`](include/waveduct/waveduct.hpp), standalone substrates, and opt-in [`zephyr_host.hpp`](include/waveduct/zephyr_host.hpp)).
- [`src/`](src/): Canonical C++26 module sources (`shift_register.cppm`, `triple_buffer.cppm`, `cooldown_arbiter.cppm`, and `waveduct` partitions `:extra`, `:then`, `:route`, `:when`, `:to`, `:eval`, `:super`).
- [`tests/`](tests/): Standalone substrate tests ([`standalone_registers_test.cpp`](tests/standalone_registers_test.cpp)), C++26 module `consteval` + multithreaded suite ([`self_test.cpp`](tests/self_test.cpp)), and freestanding C++23 header proof suite ([`headers_self_test.cpp`](tests/headers_self_test.cpp)).
- [`examples/`](examples/): Heterogeneous ISR/MainLoop/DSP pipeline ([`heterogeneous_board.cpp`](examples/heterogeneous_board.cpp)), single-core `RWHead` cooldown micro-stepping ([`quota_micro_stepping.cpp`](examples/quota_micro_stepping.cpp)), and same-core dual-track paced scheduling with forward `epoch` cancellation ([`same_core_dual_track.cpp`](examples/same_core_dual_track.cpp)).
- [`docs/concurrency-model.md`](docs/concurrency-model.md): Architectural rationale covering GALS, Node/Thread/Super dimensions, Upper-Half / Lower-Half split, and Bounded KPN vs. `TripleBuffer`.
- [`docs/known-limitations.md`](docs/known-limitations.md): Out-of-band state coupling anti-patterns, async SESE + `TripleBuffer` composition rules, and `JoinSlot` reference lifetimes.

---

## Toolchain Baseline & Integration

### Track A: Zephyr RTOS Native Module (GCC 14.3+ / Zephyr SDK 1.0+, C++23)

Add `waveduct` to your workspace `west.yml` (or `ZEPHYR_EXTRA_MODULES`):

```yaml
manifest:
  projects:
    - name: waveduct
      url: https://github.com/razortail-qzxvk/waveduct
      revision: v0.3.2
      path: modules/lib/waveduct
```

Enable C++23 and `CONFIG_WAVEDUCT` in `prj.conf`, then include `<waveduct/waveduct.hpp>` (or `<waveduct/zephyr_host.hpp>` for Zephyr kernel primitives):

```ini
CONFIG_CPP=y
CONFIG_STD_CPP23=y
CONFIG_WAVEDUCT=y
```

### Track B: CMake C++23 Header-Only (`waveduct::headers`, CMake 3.20+, GCC 14.3+ / Clang 19+)

```cmake
set(WAVEDUCT_BUILD_MODULES OFF CACHE BOOL "" FORCE)
add_subdirectory(waveduct)
target_link_libraries(your_target PRIVATE waveduct::headers)
```

### Track C: CMake C++26 Modules (`waveduct::waveduct`, CMake 4.5+, Clang/LLVM 23+ with `libc++`)

```powershell
$env:LLVM_MINGW_ROOT = "C:/path/to/llvm-mingw-ucrt-x86_64"

cmake --preset llvm-mingw-release
cmake --build --preset llvm-mingw-release
ctest --preset llvm-mingw-release
```

```cmake
# Host project requires CMAKE_CXX_STANDARD >= 26 and CMAKE_CXX_MODULE_STD ON
add_subdirectory(waveduct)
target_link_libraries(your_target PRIVATE waveduct::waveduct)
# Exposes `import waveduct;`, `import shift_register;`, `import triple_buffer;`, `import cooldown_arbiter;`
```

---

## License

Licensed under the **Apache License, Version 2.0 with LLVM Exceptions** (`Apache-2.0 WITH LLVM-exception`). See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE) for details.
