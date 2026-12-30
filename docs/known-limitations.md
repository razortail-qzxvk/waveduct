# Known Limitations, Composition Boundaries & Anti-Patterns

To keep `waveduct` zero-allocation, exception-free, and cycle-predictable on bare-metal, RTOS, and heterogeneous multi-core targets, the engine enforces strict static boundaries. Review these constraints before deploying boards in production firmware.

---

## 1. Anti-Pattern: Out-of-Band State Coupling ("Unauthorized Cross-Wiring")

`waveduct` enforces causal ordering and memory visibility **only for payloads traveling inside the typed `Duct`** across `then`, `route`, `match`, `when`, and `to`.

Capturing or mutating the same external mutable object from two different graph segments via lambda reference captures, globals, or aliased pointers—informally, **"unauthorized cross-wiring"** around the circuit board—bypasses the model:

```cpp
SharedState leaked{}; // BAD: shared mutable state wired outside the duct

auto bad_board = make_board<std::type_identity<Isr50k(int)>>(
    when(to<DspCore1>() | then([&](int x) { leaked.a = x; }) | to<Isr50k>(),
         then([&](int x) { leaked.a += x; }))); // Data race & causal order violation!
```

- **Zero Protection**: C++ cannot statically forbid out-of-band lambda captures inside user closures, and `waveduct` inserts no locks or barriers to protect external side channels. Even within a single thread (`yield()` or multi-lane `RWHead`), cross-wired captures couple stages across micro-steps and break wave isolation.
- **Idiomatic Pattern for Large Buffers (`> 128 B`)**: Pass small state by value through the duct. For large non-movable buffers exceeding `max_register_slot_bytes` (`128 B`), allocate a fixed external workspace array and pass an explicit pointer (`Workspace*`) linearly through `ShiftRegister` edges (e.g., `Cap = 2` double-buffered ping-pong) so at most one active stage owns the pointed-to workspace at any instant.

---

## 2. Async SESE Single-Wave Envelope vs. Inner `TripleBuffer` & Stale-Wave Draining

### 2.1 Why `TripleBuffer` Inside an Async `when` / `route` Branch Does Not Break Backpressure

Every asynchronous `when` or `route` supernode (`has_cut == true`) carries a 1-byte single-wave lock (`uint8_t pending` or `bool busy`) probed by upstream `LocalReady`. This lock guarantees that fast branches cannot overtake slow branches across consecutive waves before confluence.

If `to<Dest, TripleBuffer>()` is placed **inside** a branch of an async `when` or `route`:

- `TripleBuffer::can_push()` still returns `true`, **but** the enclosing `WhenFrame` / `RouteFrame` remains locked (`pending != 0` / `busy == true`) until every offloaded branch returns to the enclosing domain and joins;
- Consequently, upstream `can_admit()` sees the busy SESE envelope and rejects new waves until the entire supernode drains, reducing the inner `TripleBuffer` to a 1-wave handoff.

**Idiomatic Placement**:
1. **Upstream / Entry Placement**: Place `to<Dest, TripleBuffer>()` at the board entry or upstream of synchronous/asynchronous SESE supernodes so fast producers overwrite freely while the downstream consumer pulls the freshest snapshot whenever its own SESE pipeline becomes ready.
2. **Decoupled Multi-Board Topology**: Split the hard real-time control loop and the slow telemetry/supervisory pipeline into two separate `Board` instances (as shown in [`examples/heterogeneous_board.cpp`](../examples/heterogeneous_board.cpp)), feeding the supervisory board via its own `TripleBuffer` entry or reading an atomic snapshot published by the fast board.

### 2.2 In-Flight Wave Cancellation & Emergency Stop

Because `Board` contains no dynamic queue allocator or Asynchronous Cancellation exception mechanism, waves already admitted into `ShiftRegister` cuts must drain forward to clear `WhenFrame::pending` / `RouteFrame::busy` state cleanly:

- Do **not** destroy or zero-fill a `Board` while asynchronous worker cores are mid-`conduct`.
- To implement fast fault abort or mode-switch flushing, maintain a monotonic `std::atomic<uint32_t> epoch` in board-external read-only context (or pass a generation tag in the wave payload); stages encountering a stale `epoch` can short-circuit heavy compute (`if (wave.epoch != current_epoch) return EarlyExit{};`) so stale in-flight waves drain out of the SESE registers in O(1) time.

---

## 3. Reference Lifetimes Across `JoinSlot` & Trivially Destructible Slots

To achieve zero discriminator bytes and zero runtime destructor bookkeeping on monochrome and cross-domain paths, `WhenFrame` and `ToFrame` enforce two C++ object-lifetime boundaries:

### 3.1 Lvalue Reference Lifetimes Across `when` Confluence (`SlotArgBox<T&>`)

When a `when` branch returns an lvalue reference `T&`, its `JoinSlot` stores a raw pointer `T*` and dereferences it once all branches arrive. `WhenFrame` does not copy or extend the lifetime of borrowed input arguments:

| Case | Topology & Reference Origin | Safety | Reason |
| :--- | :--- | :--- | :--- |
| **P0** | Synchronous `when` (`!is_async`), branch returns reference to `when` input | **Safe** | Caller's input argument outlives the entire synchronous fold expression. |
| **P1** | Synchronous `when`, non-final branch returns reference to a branch-local temporary | **Dangles** | Temporary is destroyed when that branch's `push` returns, before later branches join. |
| **P2** | **Async `when` (`is_async`), synchronous branch returns reference to `when` input** | **Dangles** | When fed by an upstream `ToFrame`, the input resides in `push_to_downstream`'s stack-local `taken` tuple and is destroyed as soon as that `conduct` step unwinds—before async sibling branches return and join. |
| **P3** | Sync or async `when`, branch returns reference to board-external long-lived storage | **Safe** | Referenced storage outlives the entire wave. |

Pay special attention to **P2's composition sensitivity**: inserting `to<OtherDomain>()` or `yield()` into *one* branch of a previously synchronous `when` upgrades the enclosing `WhenFrame` from `P0` to `P2`, invalidating any sibling branch that returned a borrowed reference to `when`'s input. Return values (or explicit pointers to external workspaces, `P3`) from `when` branches whenever cuts may appear inside the supernode.

### 3.2 Trivially Destructible Slot Payloads (`ValidSlotPayload`)

`DuctSlot` (backing `WhenFrame` join slots and `ToFrame` / `yield()` registers) uses an unwrapped `union` without runtime engagement flags:

- Payloads entering `when` confluence, `to` domain cuts, or `yield()` micro-steps must satisfy `std::is_trivially_destructible_v` (and payloads crossing `to` / `yield()` must fit within `max_register_slot_bytes = 128` without bare mutable `T&`).
- Non-trivially-destructible move-only types (such as `std::unique_ptr<T>`) remain supported in cut-free linear `then`, synchronous `route` / `match`, and `eval` pipelines that never park into a `DuctSlot`.

---

## 4. No Pre-Packaged RTOS Lower-Half Host Adapter Yet

`waveduct` currently ships **only the OS-agnostic upper-half dataflow kernel** (`<waveduct/waveduct.hpp>`) and standalone register/arbiter substrates, even when mounted as a native Zephyr RTOS module (`CONFIG_WAVEDUCT`). It intentionally does **not** bundle a pre-packaged RTOS lower-half host wrapper (such as the experimental `<waveduct/zephyr_host.hpp>` retired in `0.3.3`).

Designing a genuinely general, zero-footgun RTOS lower-half host is deceptively non-trivial in production firmware:

- **Static Certificate Ownership Discipline**: Enforcing single-issuance invariants for `board.issue_entry()` and `board.issue_rw_head<D>()` across `constinit` translation units without dynamic registration or hidden global locks.
- **Admission Locking Trade-offs**: Choosing between ISR-safe spinlocks (`k_spinlock`), priority-inheriting mutexes (`k_mutex`), and lock-free single-producer paths at `EntryCert` boundaries under board-specific interrupt-latency budgets.
- **Zero-Heap C/ISR Interop & Startup Causality**: Bridging C driver/ISR callbacks to anonymous graph `Root` types via `.rodata` trampolines while ordering thread startup, SMP CPU pinning (`same_core`), and initial wave arming cleanly.
- **Dual-Track Time & Event Hosting**: Coupling event-driven doorbells (`DomainDesc::notify`) with wall-clock periodic ticks (`ms -> Strides` / `Quotas`) without spurious self-wakeups or burst starvation.

Until these lower-half patterns have been thoroughly battle-tested and distilled across real industrial firmware deployments, downstream projects should write a thin, project-specific lower-half host layer directly against their native RTOS primitives. An official RTOS host adapter will only be reintroduced once its abstractions are proven mature in production.
