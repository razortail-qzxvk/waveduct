# Concurrency Model & Architectural Rationale

This document defines the concurrency model, three-dimensional orthogonal mechanics, upper-half / lower-half host contract, and formal determinism boundaries of `waveduct`. For anti-patterns and low-level C++ lifetime constraints, see [`known-limitations.md`](known-limitations.md).

---

## Core Positioning & Design Philosophy

Conventional imperative programs (`;`, `if`, `while`) organize computation around the control-flow graph of a sequential instruction pointer, bolting concurrency onto imperative threads via callbacks, locks, or dynamically scheduled queues. In high-rate bare-metal control loops, RTOS firmware, and heterogeneous multi-core (SMP/AMP) systems, subordinating dataflow to dynamic control flow often introduces heap allocations, opaque synchronization barriers, and interleaving races that are difficult to verify statically.

`waveduct` inverts this structural hierarchy:

- **Causal Dataflow as the Static Primary Structure**: Computation is expressed as a **static software circuit board (`Board`)** whose full C++ type and memory layout are fixed at compile time.
- **Physical Contexts as Segmented Execution Heads**: CPU/DSP cores, hardware interrupts (ISRs), and OS threads act as segmented read/write execution heads (`EntryCert`, `RWHeadCert`, `RWHead`) attached to explicit register cuts on the board under move-only linear capability tokens.
- **Globally Asynchronous, Locally Synchronous (GALS)**: Cut-free subgraphs within a single execution domain collapse into synchronous function-call chains (`0` atomic instructions, `0` state bytes). Cross-context boundaries pass exclusively through hardware SPSC register substrates whose weakest sound synchronization policy is deduced statically from physical domain coordinates.
- **Bounded Determinism Separated from Overwrite Sampling**: Default cuts form a capacity-constrained **Bounded Kahn Process Network (KPN)**—isomorphic to a deterministic 1-safe Single-Entry Single-Exit (SESE) Petri net subclass—whose output sequence is invariant to thread and interrupt scheduling jitter. Where fast producers must publish state to much slower consumers without backpressure, an explicit wait-free triple-buffer channel exits the lossless Kahn regime by design.

> **Dual-Track Packaging (`C++26 Modules` & `C++23 Headers`)**: The canonical kernel lives in C++26 modules (`src/*.cppm`) and is mirrored 1-to-1 as freestanding GCC 14.3+ / Clang C++23 headers (`include/waveduct/*.hpp`) with identical memory layout, synchronization policies, and `consteval` verification semantics.

---

## 1. Three Orthogonal Dimensions: Node, Thread, and Super

`waveduct` decomposes static concurrent software circuits into three orthogonal responsibilities:

### 1.1 Node Dimension (Causal SESE Algebra)

The node dimension expresses local causal partial order as closed **Single-Entry Single-Exit (SESE)** supernodes over a left-associated expression tree:

- **Left-Associated Sequential Composition (`a | b`)**: Each node descriptor holds only its predecessor `pred` (normalized recursively via `left_associate`) without carrying a successor template parameter, so `(a | b) | c` and `a | (b | c)` normalize to the exact same C++ type.
- **Linear Morphism (`then(fn)`)**: Consumes upstream arguments and pushes the result downstream; `void` returns eliminate automatically to an empty argument pack, while lvalue references (`T&`) pass through without decay.
- **Exclusive Coproduct (`route` and `match`)**: `route(sel, b0, ...)` borrows arguments as `const T&...` to compute an arm index and transfers full payload ownership to the single selected branch, requiring homogeneous output ducts across all arms. `match` maps `std::variant` values onto zero-overhead index dispatch and arm unpacking, supporting both selector-projected `match(sel, subs...)` and chained `match(subs...)` directly consuming an upstream single-argument `std::variant` (avoiding an identity projection closure and extra `ThenFrame`).
- **Parallel Tensor Product (`when(b0, b1, ...)`)**: Broadcasts read-only `const T&...` borrows across $N$ branches ($1 \le N \le 255$) and concatenates heterogeneous branch outputs in declaration order (`void`-returning branches act as zero-byte unit elements).

### 1.2 Thread Dimension (`Domain`-Coupled Ducts & GALS Register Cuts)

Rather than querying runtime scheduler pointers dynamically, the thread dimension encodes physical topology directly into the compile-time channel signature (`Duct`):

```cpp
std::type_identity<Domain(Args...)>
```

Each `Domain<DomainDesc{.core, .thread, .notify}, LaneId>` statically identifies a physical core index `.core`, a preemption thread or ISR context `.thread`, an optional non-blocking wakeup doorbell function pointer `.notify`, and a cooperative logical lane `Domain::lane<Id>` sharing the same physical thread.

- **Polarized SESE Domain Conservation**: `then`, `route`, `match`, and `when` strictly conserve `Domain` from entry to exit. If a branch inside `when` or `route` offloads work to another domain via `to`, it must return to the enclosing domain via `to` before confluence. Consequently, SESE confluence state is read and mutated solely by the enclosing domain and **never requires atomic read-modify-write (RMW) instructions**.
- **Sole Domain-Crossing Primitive (`to`) & Same-Domain Evaporation**: `to<Dest, ...>()` is the only primitive permitted to change `Domain`. When `SrcDomain == DestDomain`, `to` obeys the functor identity law and **evaporates to 0 bytes** during materialization. Across distinct domains, `to` statically requires trivially destructible payloads, no bare mutable lvalue references (`T&`), and a slot size within `max_register_slot_bytes` (`128 B`).
- **Three Topology-Deduced Synchronization Policies**: Each materialized `ToFrame` inherits directly from a standalone register substrate and selects the weakest sound synchronization policy at compile time:
  1. `single_thread` (`Src.core == Dst.core && Src.thread == Dst.thread`, cross-`lane` or intra-lane `yield()`): plain non-atomic loads/stores, 1-byte compact alignment, and **compile-time suppression of `DomainDesc::notify` doorbell calls** so a thread never issues spurious self-wakeup syscalls;
  2. `same_core` (`Src.core == Dst.core && Src.thread != Dst.thread`, e.g., single-core MCU `ISR <-> MainLoop`): `memory_order_relaxed` single-instruction accesses paired with compiler `std::atomic_signal_fence`, **zero hardware bus barrier instructions**;
  3. `cross_core` (`Src.core != Dst.core`, SMP/AMP): `load(acquire)` / `store(release)` (or single-byte `exchange(acq_rel)` in `TripleBuffer`) with **128-byte cache-line isolation** between control cursors and payload slots to eliminate cross-core false sharing.

### 1.3 Super Dimension (In-Place Frame Materialization, Single-Wave Envelopes & Post-Order URIs)

The super dimension materializes abstract graph descriptors into immovable static or stack-resident frame trees (`Board`) and extracts all asynchronous cuts at compile time:

- **`MakeSucc` Backward Prvalue Nesting & Zero-Overhead `Board`**: `materialize` passes prvalue constructor factories backward from `EndSink` to entry, constructing the entire frame tree in place at its final address via C++17 guaranteed copy elision (`0` heap allocations, `0` moves, `sizeof(Board) == Board::root_bytes` with zero administrative bytes, and full `constinit` static residency). Cut-free monochrome graphs (`Evaluable<D, Graph, Args...>`) can also be evaluated directly via `eval<D>(g, args...)` without materializing a `Board`.
- **Monochrome `0 B` Fast Path vs. `1 B` Async SESE Envelope**: `has_cut` determines at compile time whether a supernode encloses any register cut (`is_async`). Cut-free `route`/`when` frames occupy **0 state bytes** (`when` joins statically on its final branch `I + 1 == branch_count`). Async `route`/`when` frames add **1 byte** of non-atomic state (`bool busy` or `uint8_t pending`), paired with upstream `LocalReady` probing to enforce at most `1` wave in flight inside that SESE envelope so fast branches cannot overtake slow branches out of causal order.
- **Post-Order DAG DFS (`ExtractUriSet`) & `consteval` Chaos Model Checking**: Without runtime vtables or pointer arrays, `ExtractUriSet` performs a compile-time post-order DFS over `Root`, generating zero-storage member-offset paths (`Uri<StepDown, StepBranch<I>, ...>`) for every materialized `ToFrame`. `Board::all_to_frame_refs()` is restricted to `consteval` (invisible at runtime so capability isolation cannot be bypassed), allowing arbitrary multi-core, ISR, and multi-lane interleavings to be model-checked inside `static_assert` via deterministic pseudo-random scheduling (SplitMix64).

---

## 2. Upper-Half / Lower-Half Split & Orthogonal Capability Tokens

To run unmodified across bare-metal loops, RTOS kernels, desktop thread pools, and AMP firmware, the super dimension separates the freestanding **upper-half** dataflow kernel from the platform-specific **lower-half** host adapter.

### 2.1 Orthogonal Admission vs. Stepping Capabilities (`EntryCert` vs. `RWHeadCert`)

A circuit board exposes two orthogonal authorities, represented as move-only linear tokens anchored directly to `Root*` (decoupled from the outer `Board` container type):

1. **Entry Admission Token (`EntryCert<InDuct, Root>`)**:
   - Exclusively injects external waves into the board's `EntryDomain` (`can_admit()` / `try_admit(args...)` / `admit(args...)`). Carries no `conduct` interface and does not require the first frame to be a `ToFrame`.
2. **Read/Write Head Stepping Token (`RWHeadCert<Root, D>`)** (valid iff `UriSetForRoot<Root, D>::size > 0`):
   - Exclusively discharges ready `ToFrame` cuts owned by destination domain `D` (`has_ready()` / `ready_count()` / `conduct()` / `conduct(budget)` / `conduct_until_quiescent()`), upholding the single-consumer invariant of the underlying SPSC registers. Carries no `admit` interface.

`Board` itself remains stateless and provides `constexpr noexcept` issuance primitives:

- **Targeted issuance**: `board.issue_entry()` and `board.issue_rw_head<D>()` (usable directly at namespace scope on `constinit` static boards);
- **Bijective bundle**: `board.bind_certs<Ds...>()` statically verifies via a finite-set pigeonhole check that `Ds...` forms a duplicate-free bijection with `Board::RWHeadDomains`, returning `std::tuple<EntryCert<...>, RWHeadCert<Root, Ds>...>` (a pure source domain with no inbound `ToFrame` occupies no `RWHeadCert` slot; a cut-free board's `bind_certs<>()` returns a 1-tuple `std::tuple<EntryCert<...>>`).

Because `EntryCert` and `RWHeadCert` are decoupled, round-trip boards returning to an origin lane (e.g., `SlowLane -> DspCore -> SlowLane`) or self-yielding boards (`SlowLane` with `yield()`) can freely enroll their `RWHeadCert` in a multi-lane `RWHead` alongside pure downstream boards.

### 2.2 Contract Between the Freestanding Upper Half and Physical Host Lower Half

- **Upper-Half Freestanding Kernel (`src/*.cppm` / `include/waveduct/waveduct.hpp`)**:
  Delivers only the passive `Board`, non-blocking tokens `EntryCert` / `RWHeadCert`, and same-thread multiplexer `RWHead`—with **zero blocking primitives, zero OS headers, and zero dynamic allocation**. Unrecoverable contract violations fail compilation in `consteval` contexts and route at runtime through the user-supplied `extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept` before trapping.
- **Lower-Half Physical Host Adapter (e.g., `include/waveduct/zephyr_host.hpp` `waveduct::zephyr`)**:
  Adapts the freestanding kernel to concrete OS or hardware primitives across four responsibilities:
  1. **Board Residency & One-Shot Issuance Guard**: Either reside in `constinit` static storage with compile-time token issuance, or wrap runtime boards in a one-shot issuance guard (e.g., `HostedBoard`);
  2. **Multi-Producer Entry Upgrade (SPSC $\to$ MPSC)**: `EntryCert` targets the zero-overhead single-producer path; when multiple threads, SMP cores, or ISRs contend for the same board entry, the host serializes admission (e.g., `SpinSharedEntry` via interrupt-masking `k_spinlock` in Zephyr—note that under `CONFIG_SMP=y`, threads sharing a `.core` coordinate to deduce `same_core` must be pinned via `k_thread_cpu_pin`, whereas unpinned cross-core producers must use a distinct `.core` to deduce `cross_core`);
  3. **Physical Doorbell Binding (`DomainDesc::notify`)**: Connects the `noexcept` notification hook to platform wakeup primitives (e.g., ISR-safe `SemDoorbell` backed by a binary `k_sem`), following a drain-before-sleep loop to avoid lost wakeups;
  4. **Worker Loops & Type-Erased Driver Trampolines**: Drives `RWHeadCert` / `RWHead` via drain-until-quiescent loops (`run_worker_loop`) or dual-track paced loops (`run_paced_worker_loop`), and exposes zero-allocation `.rodata` function-pointer trampolines (`StaticEntryRef` / `make_static_entry_ref`) when crossing legacy C/C++ driver headers.

---

## 3. Determinism Boundary: Bounded Kahn Networks vs. Wait-Free Overwrite

`to` supports two SPSC register substrates with fundamentally different formal guarantees:

### 3.1 Bounded Kahn Process Network Regime (`to<Dest, Cap>()` / `ShiftRegister`)

Default `to<Dest, Cap>()` (default `Cap = 4`; `[0, 2*Cap)` mirrored divisionless ring cursor for `Cap >= 2` and 1-byte flip-flop specialization for `Cap == 1`) pairs bounded FIFO storage with downstream `LocalReady` probing. An upstream producer or cut conducts only when every reachable next-hop register has free space and all intervening async `when`/`route` envelopes are idle.

Within this regime, the subgraph forms a capacity-constrained **Bounded Kahn Process Network (1-safe SESE deterministic Petri net subclass)**:

- **Lossless & Schedule-Invariant**: No in-flight wave is dropped or reordered; output sequences are uniquely determined by input sequences regardless of multi-core speed ratios or interrupt preemption timing.
- **Engineering Cost**: Backpressure is explicit—`Cap` must be sized for expected bursts (or paired with `Cap = 2` double-buffered workspace pointers), and external pulse sources must handle full-pipeline rejection via `can_admit()` / `try_admit()`.

### 3.2 Exiting the Kahn Regime (`to<Dest, TripleBuffer>()`)

`to<Dest, TripleBuffer>()` replaces FIFO queueing with a 3-slot wait-free O(1) latest-value mailbox:

- Producer `can_push()` is **unconditionally `true`**, severing downstream backpressure from hard real-time producers;
- Each write seals a private slot and publishes it via a single-byte atomic swap while setting `fresh_bit`, **overwriting and retiring any unconsumed intermediate frame**.

> [!IMPORTANT]
> **Cross-Rate Selection Rules & Async SESE Composition Boundary**
>
> - **When to Use (`Producer Rate >> Consumer Rate`)**: High-frequency ISRs or fast control loops publishing tear-free latest state snapshots to slower telemetry, diagnostics, or supervisory protection loops.
> - **When to Avoid (Nominal Equal or Near-Equal Rates)**: Never place `TripleBuffer` between domains running at comparable rates; slight phase drift causes non-deterministic single-frame drops and dry polls. Use `ShiftRegister<Cap>` for equal-rate or integer-locked pipelines.
> - **Async SESE Single-Wave Lock Boundary**: Placing `to<Dest, TripleBuffer>()` *inside* a branch of an async `when` or `route` does not make the enclosing supernode wait-free—the supernode's 1-byte single-wave lock (`pending` / `busy`) still limits the region to 1 wave in flight. Place `TripleBuffer` **at the board entry / upstream of SESE supernodes**, or decouple fast and slow paths into separate `Board` instances sharing a lock-free snapshot buffer.

---

## 4. Intra-Domain `yield()` Micro-Stepping & `CooldownArbiter` Multiplexing

### 4.1 `yield()` and Reverse-Topological Draining

Cooperative time-slicing (micro-stepping) of long single-core computations requires neither stackful fibers nor heap-allocated coroutine frames. `waveduct` unifies `yield()` directly into `:to` as `ToNode<Unbound, YieldSpec>`:

- Resolves `DestDomain = SrcDomain` with `evaporate_same_domain = false`, `Cap = 1`, `single_thread` non-atomic policy, and suppressed doorbell notifications;
- Marks `has_cut == true` (`eval` statically rejects graphs containing `yield()`, requiring `Board` residency);
- Because `ExtractUriSet` uses post-order traversal (`TypeLists<DownList, SelfList>`), downstream `yield()` cuts precede upstream `yield()` cuts inside `RWHeadCert::conduct`. Stepping a multi-stage lane naturally obeys **reverse-topological draining**: an in-flight wave finishes its remaining downstream micro-steps and frees slots before upstream stages pull the next wave in, minimizing single-wave in-flight latency.

### 4.2 `CooldownArbiter` (`Strides` / `Quotas`) and Multi-Lane `RWHead`

When a single physical thread (identical `.core` and `.thread`) hosts multiple cooperative lanes (`Domain::lane<1>`, `lane<2>`, ...) operating at different priority ratios, `make_rw_head<Arbiter>(units...)` recursively binds `RWHeadCert` leaves or sub-`RWHead` trees (`ValidRWHeadUnit`) into a zero-atomic single-thread execution head tree driven by the standalone `cooldown_arbiter` substrate:

- **Two Static Ratio Shells**:
  - `Strides<S0, S1, ...>`: Directly specifies the cooldown stride assigned to each lane after conducting `1` step (zero LCM scaling);
  - `Quotas<Q0, Q1, ...>`: Specifies target execution quota weights, converted at compile time via overflow-checked `gcd`/`lcm` into `stride_i = LCM / Q_i`.
- **Three Deterministic Arbitration Properties**:
  1. **Overflow-Free Relative Reduction**: Each step subtracts only the minimum cooldown among currently *ready* lanes (`min_cd`), keeping every lane's state strictly bounded within `[0, max(stride)]`;
  2. **Idle Capping Without Debt Accumulation**: Unready lanes clamp at cooldown `0` without banking historical idle credit (preventing CPU starvation bursts upon wakeup), while partially cooled lanes cannot bypass remaining cooldown by briefly going idle;
  3. **Slow-Lane Tie-Breaking & Backpressure Work Conservation**: When multiple ready lanes hit `cooldown == 0` simultaneously, the lane with the larger stride (lower frequency) steps first to bound tail latency; if a fast lane stalls on downstream backpressure (`!has_ready()`), the arbiter automatically skips it and advances ready slower lanes to drain downstream capacity without deadlock;
  4. **Hierarchical Tree Composition & Group Bandwidth Inheritance (HFQ)**: Subsystems can encapsulate internal lanes into a sub-`RWHead` and enroll it inside a parent `make_rw_head` (freely mixing `Quotas` and `Strides` across tree levels while preserving strict 1-cut-per-`conduct(1)` quantum semantics); when a sibling lane inside a subtree goes idle, remaining ready siblings in that subtree inherit the group's full parent quota before yielding capacity to external groups.

### 4.3 Same-Core Thread Collapse, Self-Fed Lanes & Dual-Track Paced Scheduling

On a single-core MCU or CPU-pinned affinity shard (identical `.core`), hardware interrupt lines and preemptive RTOS threads act as peer `.thread` coordinates (`same_core`: zero hardware bus barriers). Combined with the asymmetry between `to` evaporation and synchronization policy deduction, a single physical `Worker` thread can host both event-driven ingress and multi-rate periodic tasks without locks or colliding OS timers:

- **Non-Evaporating `Worker -> to<Worker::lane<K>, 1>()` Self-Fed Boards**: Evaporation compares full C++ domain types `std::same_as<Src, Dst>` (sensitive to `LaneId`), whereas `DeducedPolicy` compares only `(core, thread)` (insensitive to `LaneId`). A board from `Worker` (`lane<0>`) to `Worker::lane<K>` ($K \neq 0$) therefore materializes a real 1-slot latch and issues an `RWHeadCert`, while compiling down to `single_thread` (non-atomic accesses and **compile-time suppression of `.notify` self-wakeups**).
- **Burst Draining (`conduct_until_quiescent`) vs. Dual-Track Stride Pacing (`conduct(budget)` + `conduct(1)`)**:
  - Under `conduct_until_quiescent()`, `Quotas` / `Strides` arbitrates bursts to completion; mixing permanently armed periodic lanes into the same `RWHead` would keep aggregate `has_ready() == true` and prevent doorbell sleep.
  - Separating **two same-thread `RWHead`s** (see [`examples/same_core_dual_track.cpp`](../examples/same_core_dual_track.cpp) and `waveduct::zephyr::run_paced_worker_loop`) pairs an **asynchronous ingress head** (`async_head.conduct(burst_budget)`, bounding burst work so ingress storms never starve periodic safety checks) with a **paced periodic head** re-armed on each base tick $\Delta t$ and advanced by **a single quantum `paced_head.conduct(1)`**. Under `conduct(1)`, `Quotas<Q_1, \dots, Q_m>` acts as a phase-staggered multi-rate cooperative scheduler whose effective period for lane $i$ (spanning $\text{Slices}_i$ micro-steps) is $\text{Period}_i = \Delta t \cdot \frac{\sum_k Q_k}{Q_i} \cdot \text{Slices}_i$, while doorbell sleep observes only `async_head.has_ready()`.
