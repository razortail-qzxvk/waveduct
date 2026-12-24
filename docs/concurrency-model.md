# Concurrency Model & Architectural Rationale

This document summarizes the three-dimensional conceptual model and physical C++26 mechanics behind `waveduct`. For current design boundaries, early-stage scheduling caveats, and anti-patterns, see [`known-limitations.md`](known-limitations.md).

---

## 1. Three Orthogonal Dimensions: Node, Thread, and Super

`waveduct` decomposes static concurrent software circuits into three orthogonal responsibilities:

### 1.1 Node Dimension (Causal SESE Algebra)

Classical imperative code (`;`, `if`, `while`) walks a sequential control-flow graph with a single instruction pointer. `waveduct` expresses causal partial order as closed **Single-Entry Single-Exit (SESE)** supernodes over a left-associated expression tree:

- **Sequential Composition (`a | b`)**: Node descriptors store only `pred` (via `left_associate`), so `(a | b) | c` and `a | (b | c)` normalize to the exact same C++ type without carrying a `Succ` template parameter.
- **Linear Morphism (`then(fn)`)**: Applies `fn` to incoming values; `void` returns eliminate automatically to an empty pack, while lvalue references (`T&`) pass through without decay.
- **Exclusive Coproduct (`route(sel, b0, ...)` and `match(sel, b0, ...)`)**: `route` borrows arguments as `const T&...` for index selection and forwards full ownership into the single chosen branch; `match` lowers `std::variant`-producing selectors directly onto `then | route`. All branches must converge to an identical output duct.
- **Parallel Product (`when(b0, b1, ...)`)**: Broadcasts incoming arguments as `const T&...` across $N$ branches and flattens heterogeneous branch outputs in declaration order (`void` branches act as unit elements).

### 1.2 Thread Dimension (`Domain`-Coupled Ducts & Hardware Registers)

Rather than treating execution contexts as runtime scheduler pointers queried dynamically, `waveduct` encodes physical topology directly into the compile-time channel signature (`Duct`):

```cpp
std::type_identity<Domain(Args...)>
```

Each `Domain<DomainDesc{.core, .thread, .notify}, LaneId>` identifies a physical CPU/DSP core, a preemption thread or ISR context, an optional non-blocking doorbell hook (`notify`), and a logical cooperative lane (`Domain::lane<Id>`) sharing the same thread.

- **Polarized SESE Domain Conservation**: `then`, `route`, and `when` strictly conserve `Domain` from entry to exit. Any branch that offloads work to another domain inside `when` or `route` must return to the enclosing domain before confluence. Consequently, `when` and `route` confluence counters never require atomic read-modify-write instructions.
- **Exclusive Domain-Crossing Primitive (`to`)**: `to<Dest, ...>()` is the sole construct permitted to change `Domain`. When `SrcDomain == DestDomain`, `to` obeys the functor identity law and evaporates to **zero bytes** during materialization.
- **Topology-Deduced Synchronization Policies**: Across distinct domains, `ToFrame` inherits from a standalone hardware register substrate (`shift_register` / `triple_buffer`) and selects the weakest sound memory-order policy at compile time:
  1. `single_thread` (`Src.core == Dst.core && Src.thread == Dst.thread`, distinct `lane_id` or `yield()`): plain non-atomic loads/stores, 1-byte alignment.
  2. `same_core` (`Src.core == Dst.core && Src.thread != Dst.thread`, e.g., single-core MCU `ISR <-> MainLoop`): `memory_order_relaxed` single-instruction accesses paired with compiler `std::atomic_signal_fence`, **zero hardware bus barriers**, 1-byte line alignment.
  3. `cross_core` (`Src.core != Dst.core`, SMP/AMP): `load(acquire)` / `store(release)` (or `exchange(acq_rel)` in `TripleBuffer`) with **128-byte cache-line isolation** between control cursors and payload slots to eliminate false sharing.

### 1.3 Super Dimension (In-Place Board Materialization & Static Cut Extraction)

The super dimension anchors the abstract graph into immovable static or stack memory (`Board`) and partitions driving authority across execution heads:

- **`MakeSucc` Prvalue Nesting**: Backward `materialize` threads prvalue factory closures from `EndSink` back to entry. Combined with aggregate `ProductBox` branch storage, every frame constructs directly at its final memory address via C++17 guaranteed copy elision (`0` heap allocations, `0` moves).
- **Monochrome Fast Path vs. 1-Byte Async Envelope**: `has_cut` statically detects whether a `when` or `route` supernode encloses any register cut (`is_async`). Cut-free supernodes carry **0 state bytes** (`RouteState<false>`, `WhenState<false>`) and trigger `when` confluence statically on the last branch (`I + 1 == branch_count`). Async supernodes add only a **1-byte** state (`bool busy` or `uint8_t pending`), enforcing a single-wave-in-flight envelope across the SESE region so fast branches cannot overtake slow branches out of causal FIFO order.
- **Post-Order DAG DFS (`ExtractUriSet`) & Capability Bijection (`RWHeadCert`)**: Without storing runtime pointer tables, `ExtractUriSet` performs a compile-time post-order DFS over the materialized `Root` type, producing zero-storage member-offset paths (`Uri<StepDown, StepBranch<I>, ...>`) for every materialized `ToFrame`. `board.bind_certs<Ds...>()` verifies a compile-time bijection against `Board::Domains` and issues one move-only `RWHeadCert` per domain (`admit` enabled iff `D == EntryDomain`; `conduct` enabled iff `D` owns destination `ToFrame` cuts).
- **`consteval` Global Chaos Model Checking**: `Board::all_to_frame_refs()` is marked `consteval`—inaccessible at runtime so capability isolation cannot be bypassed, yet enabling deterministic SplitMix64 random-interleaving model checking across all cores, ISRs, and lanes inside `static_assert` proofs.

---

## 2. Kahn Determinism vs. Wait-Free Overwrite (`ShiftRegister` vs. `TripleBuffer`)

`to` supports two distinct SPSC register substrates whose formal guarantees differ fundamentally:

### 2.1 Within the Kahn Process Network Regime (`to<Dest, Cap>()` / `ShiftRegister`)

By default, `to<Dest, Cap>()` (default `Cap = 4`, mirrored `[0, 2*Cap)` divisionless ring for `Cap >= 2` and 1-byte flip-flop for `Cap == 1`) pairs bounded FIFO storage with `LocalReady` downstream probing. Before a producer admits a wave or a consumer pops a `ToFrame`, `LocalReady::check` verifies that every reachable next-hop register has space and no intervening async `when`/`route` envelope is `busy`.

Under this contract, the subgraph forms a bounded **Kahn Process Network (KPN)**:
- **Lossless & Order-Preserving**: No token is dropped or reordered; output sequences depend solely on input sequences, invariant to thread scheduling jitter.
- **Engineering Cost**: Graph authors must account for backpressure—sizing `Cap` to absorb expected bursts (or ping-ponging explicit workspace pointers `Ws*` with `Cap = 2`) and handling `busy` rejection via `can_admit()` / `try_admit()` at external boundaries.

### 2.2 Exiting the Kahn Regime (`to<Dest, TripleBuffer>()`)

`to<Dest, TripleBuffer>()` replaces the FIFO queue with a 3-slot wait-free O(1) overwrite mailbox:
- `can_push()` is **unconditionally `true`**, severing upstream backpressure so hard real-time producers never stall on downstream busy states.
- Each producer push atomically swaps its freshly written slot into the shared middle cell and sets `fresh_bit`, **overwriting and discarding any unconsumed intermediate value**.

> [!IMPORTANT]
> **When Leaving Kahn Semantics Is Safe—and When to Avoid It**
>
> Introducing `TripleBuffer` intentionally sacrifices history completeness; the graph is **no longer a Kahn network**.
> - **Recommended (`Producer Rate >> Consumer Rate`)**: High-rate control loops or ISRs publishing tear-free latest state snapshots (telemetry, thermal interlocks, slow supervisory loops) to a much slower consumer. Because the consumer samples a quasi-continuous stream at a lower Nyquist/supervisory rate, retaining only the freshest sealed frame yields predictable behavior without blocking the fast domain.
> - **Not Recommended (Near-Equal Nominal Rates)**: Do **not** place `TripleBuffer` between domains operating at similar frequencies (or integer-locked synchronous rates). Minor phase drift or jitter near 1:1 rates causes non-deterministic single-frame drops and dry polls; use `ShiftRegister<Cap>` for equal-rate elastic phase locking.

---

## 3. Intra-Domain `yield()` and Reverse-Topological Micro-Stepping

Cooperative slicing of long single-core computations (`yield()`) requires no separate coroutine frame or external task queue. Instead, `yield()` is unified directly into `:to` as `ToNode<Unbound, YieldSpec>`:

- Resolves `DestDomain = SrcDomain` with `evaporate_same_domain = false`, `Cap = 1`, `single_thread` policy (zero atomics), and suppressed doorbell notifications.
- Marks `has_cut == true`, so `eval` statically rejects graphs containing `yield()` and requires `make_board` materialization.
- Because `ExtractUriSet` records `TypeLists<DownList, SelfList>` (post-order DFS), downstream `yield()` cuts precede upstream `yield()` cuts inside `RWHeadCert::conduct`. Consequently, stepping a multi-stage micro-stepped lane naturally obeys **reverse-topological draining**: an in-flight wave advances through its remaining downstream micro-steps before upstream stages pull the next wave forward.
