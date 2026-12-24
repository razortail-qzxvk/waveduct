# Known Limitations, Early Designs & Anti-Patterns

To keep `waveduct` zero-allocation, exception-free, and cycle-predictable on bare-metal and heterogeneous embedded targets, several structural trade-offs and early-stage compromises exist in `v0.2.0`. Read these boundaries carefully before deploying boards in production firmware.

---

## 1. Anti-Pattern: Out-of-Band State Coupling ("Unauthorized Cross-Wiring")

`waveduct` enforces causal ordering and memory visibility **only for payloads traveling inside the typed `Duct`** across `then`, `route`, `when`, and `to`.

Capturing or mutating the same external object from two different graph segments via lambda captures, globals, or aliased pointers—informally, **"unauthorized cross-wiring" (私拉电线)** around the circuit board—completely bypasses the model:

```cpp
SharedState leaked{}; // BAD: shared mutable state wired outside the duct

auto bad_board = make_board<std::type_identity<Isr50k(int)>>(
    when(to<DspCore1>() | then([&](int x) { leaked.a = x; }) | to<Isr50k>(),
         then([&](int x) { leaked.a += x; }))); // Data race & causal order violation!
```

- **Zero Protection**: `waveduct` cannot detect out-of-band lambda captures in C++26 and inserts no locks or barriers to protect them. Even within a single thread (`yield()` or multi-lane `RWHead`), cross-wired captures couple stages across micro-steps and destroy wave isolation.
- **Idiomatic Alternative**: Pass state explicitly through the duct by value, or—for large non-movable buffers exceeding `max_register_slot_bytes` (`128 B`)—pass an explicit workspace pointer (`Workspace*`) linearly through `ShiftRegister` edges (e.g., `Cap = 2` double-buffered ping-pong) so only one active stage owns the pointed-to workspace at any instant.

---

## 2. Early Design: Passive `Board` vs. Active `RWHead` (`ValidCoopCert`)

`Domain::lane<Id>` and `make_rw_head<Quotas...>(certs...)` provide a zero-atomic quota multiplexer for sharing a single physical thread across multiple logical lanes (e.g., fast loop vs. micro-stepped calibration lane).

In `v0.2.0`, this scheduler layer is an early foundational mechanism built around an inherent tension between **passive boards** and **active execution heads**:

- A materialized `Board` is passive (lazy): nothing executes unless external code injects a pulse via `cert.admit(...)` on its `EntryDomain`.
- `RWHead`, by contrast, models an active execution head stepping ready `ToFrame` registers (`conduct`) according to compile-time LCM `Quotas...`, and deliberately **forbids `EntryDomain` certificates** (`ValidCoopCert` requires `!T::is_entry_domain`) while exposing no `admit` method of its own.

Why sidestep `admit` inside `RWHead`? Generating input pulses inside a quota stepper conflates *when an external event occurs* with *how compute slices are budgeted*. Current `v0.2.0` usage therefore relies on one of two patterns:
1. **Dedicated Trigger Engine**: Let an ISR or primary thread domain (e.g., `MainLoop` / `lane<0>`) hold the `EntryDomain` certificate and act as the pulse generator charging the first `to<MainLoop::lane<k>>()` register, while `RWHead` exclusively discharges `lane<1>`, `lane<2>`, etc.
2. **Non-Function / Stateful Pipeline Tasks**: Structure `RWHead`-driven lanes around tasks fed by upstream registers (`ShiftRegister` / `TripleBuffer`) rather than direct synchronous function-call entry points.

Future pre-`1.0` iterations may refine time-budgeted driving (`conduct_while` / hardware cycle-counter adapters) once validated across more bare-metal control loops.

---

## 3. Reference Lifetimes Across `JoinSlot` & Trivial-Destructibility Slots

To achieve zero discriminator bytes and zero runtime bookkeeping on monochrome fast paths, `WhenFrame` and `ToFrame` impose two low-level C++ lifetime boundaries:

### 3.1 Dangling Lvalue References Across `when` Confluence (`SlotArgBox<T&>`)

When a `when` branch outputs an lvalue reference `T&`, its `JoinSlot` stores a raw pointer `T*` and dereferences it once all branches arrive. Because C++ lacks borrow-checker lifetime annotations, `WhenFrame` does not pin incoming arguments in an internal heap or optional frame slot:

| Case | Topology & Reference Origin | Status | Reason |
| :--- | :--- | :--- | :--- |
| **P0** | Synchronous `when` (`!is_async`), branch returns reference to `when` input | Safe | Caller's input argument outlives the full synchronous fold expression. |
| **P1** | Synchronous `when`, non-final branch returns reference to a branch-local temporary | **Dangles** | Temporary dies at the end of that branch's `push` expression before later branches finish. |
| **P2** | **Async `when` (`is_async`), synchronous branch returns reference to `when` input** | **Dangles** | When fed by an upstream `ToFrame`, the input lives in `push_to_downstream`'s local `taken` stack tuple and dies when that `conduct` step unwinds—before async sibling branches arrive. |
| **P3** | Sync or async `when`, branch returns reference to board-external long-lived storage | Safe | Referenced object outlives the entire wave. |

Note **P2** in particular: adding `to<OtherDomain>()` or `yield()` to *one* branch of a `when` upgrades the enclosing `WhenFrame` from synchronous (`P0`) to asynchronous (`P2`), invalidating any sibling branch that returned a borrowed reference to `when`'s input. Return values (not references) from `when` branches unless referencing long-lived external workspaces (`P3`).

### 3.2 Trivially Destructible Register & Join Payloads

`DuctSlot` (used by `WhenFrame` join slots and `ToFrame` / `yield()` registers) uses an unwrapped `union Storage` without `std::optional` engagement flags or destructor tracking:

- Payloads entering `to`, `yield()`, or `when` confluence must satisfy `std::is_trivially_destructible_v` (and value packs crossing `to`/`yield()` must not exceed `max_register_slot_bytes = 128`, nor contain bare mutable `T&`).
- Non-trivially-destructible move-only types (such as `std::unique_ptr<T>`) remain supported in cut-free linear `then`, synchronous `route`, `match`, and `eval` pipelines that do not park into a `DuctSlot`.
