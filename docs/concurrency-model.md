# Concurrency Model & Architectural Rationale

This document summarizes the conceptual model and physical C++ design tradeoffs behind `waveduct`.

---

## 1. Two Models of Execution: Sequential Control vs. Causal Dataflow

Software concurrency sits at the boundary between two distinct models of computation:

1. **Sequential Control Flow ("Tape 1")**: Classical imperative execution built from `;`, `if`, and `while`. A single program counter walks a control-flow graph (CFG) carrying one active token at a time. When multiple execution heads (threads or fibers) share mutable memory on this sequential substrate without structural awareness of one another, external synchronization primitives (locks, atomics, memory barriers) become mandatory.
2. **Causal Dataflow Graphs ("Tape 2")**: Directed acyclic graphs (DAGs) whose edges represent causal partial order (data readiness) rather than instruction-pointer jumps, and where multiple tokens may inhabit parallel branches simultaneously—analogous to synchronous reactive circuits, Petri nets, or structured sender/receiver graphs.

In pure causal hardware (such as self-timed asynchronous logic), no global stepper or task queue exists: signals propagate wherever upstream inputs converge. When embedding a causal dataflow model inside C++ on a sequential von Neumann CPU, however, two explicit bridges are required:

- **Payload boundaries** where values enter the causal graph from sequential code (`admit` or open-circuit `push`) and exit back into sequential side effects (`commit`).
- **Execution multiplexing** when the sequential host wishes to interleave, budget, or deterministically simulate multiple concurrent branches on a single execution head (`frontier` + `yield`).

---

## 2. Minimal SESE Algebra & Compile-Time Dual Wiring

`waveduct` restricts graph composition to closed **Single-Entry Single-Exit (SESE)** supernodes so that every split of active wavefront heads has a statically paired confluence point:

- **Composition (`a | b`)**: Sequential morphism composition over open or closed subgraphs.
- **Product (`when(b0, b1, ...)`)**: Logical AND / fork-join supernode. A single incoming head splits into $N$ concurrent branch heads and collapses back into a single downstream head once all $N$ branches arrive (`void()` outputs act as unit elements). Incoming payloads—including move-only types—are pinned in the enclosing `when_frame` for the duration of the wave and borrowed across branches as `const T&`, avoiding heap allocation or shared reference counting.
- **Coproduct (`route(selector, b0, b1, ...)`)**: Logical OR / exclusive conditional supernode. The selector borrows arguments via `const T&...` to choose one branch index while forwarding full value ownership into the selected branch; all branches merge into a single homogeneous output signature verified at compile time.

### Dual Passes at Compile Time (`chain` $\leftrightarrow$ `materialize`)

A causal primitive requires bidirectional information flow between upstream and downstream nodes. General-purpose frameworks such as WG21 P2300 establish a forward completion channel (`set_value` / `set_error` / `set_stopped`) alongside a runtime backward query channel (environment queries on the receiver for allocators, schedulers, and stop tokens).

Because `waveduct` targets static topologies without dynamic allocators or runtime cancellation tokens, it shifts the dual wiring entirely to compile time:

1. **Forward Pass (`operator|` $\rightarrow$ `chain`)**: Accumulates unbound node descriptors from upstream to downstream while deducing value-channel signatures via `transfer_sig`.
2. **Backward Pass (`materialize`)**: Folds downstream continuations and the optional wavefront host pointer (`Ctx`) from exit back to entry.

To ensure zero move overhead and stable internal `this` pointers (`fork_port`, `join_port`, `select_port`, `merge_port`), `when_frame` and `route_frame` delete their copy and move constructors. Variadic subgraphs are stored inside `product_box`, a structural aggregate (unlike `std::tuple`) that preserves **C++17 guaranteed copy elision** across arbitrary nesting depths.

---

## 3. Wavefront (`frontier`) and Cooperative `yield`

In a causal DAG, a **wavefront** (or antichain) is the set of active branch heads whose upstream causal dependencies are satisfied at a given logical instant. Because elements on the same wavefront are causally independent, advancing them in any order preserves partial-order correctness.

### Peak Wavefront Capacity Theorem ($W_{\max}$)

Because every `waveduct` construct is a closed SESE supernode, the maximum number of simultaneously suspended wavefront heads $W_{\max}$ is an exact compile-time constant (`max_frontier_v<Graph>`):

$$W_{\max}(\text{then}) = W_{\max}(\text{pred}), \quad W_{\max}(\text{yield}) = W_{\max}(\text{pred})$$

$$W_{\max}(\text{when}(B_1, \dots, B_k)) = \max\!\left(W_{\max}(\text{pred}),\; \sum_{i=1}^{k} W_{\max}(B_i)\right)$$

$$W_{\max}(\text{route}(B_1, \dots, B_k)) = \max\!\left(W_{\max}(\text{pred}),\; \max_{1 \le i \le k} W_{\max}(B_i)\right)$$

Consequently, `frontier_for<Graph>` allocates a fixed `std::array<frontier_task, W_max>` on the stack with zero dynamic memory and zero risk of queue overflow under the single-wave-in-flight contract.

### Zero-Byte Evaporation vs. Inline Trampoline

`yield()` is not mandatory for causal semantics; it is an opt-in handoff point between the causal graph and the sequential host:

- **Hostless Materialization (`Ctx == unbound`)**: When evaluated directly via `eval(graph)` or `materialize(graph, sink)`, every `yield_node` evaporates completely during template instantiation—adding zero bytes to the frame and compiling down to direct inlined calls.
- **Hosted Materialization (`Ctx == frontier<Cap>*`)**: Each `yield_node` materializes an inline `yield_slot` inside the static graph frame. Upon arrival, `push` parks in-flight values into the slot (collapsing lvalue references `T&` to single pointers `T*` via `slot_arg_box`, and enforcing a compile-time `4 * sizeof(void*)` value-size fuse unless waived by `allow_large_yield_v<T>`), enqueues a `{resume_thunk, this}` pair (two pointers) into `frontier`, and unwinds the C++ call stack immediately.

Compared against stackful fibers (full register-file save/restore and dedicated stacks) or general stackless coroutines (frame allocation unless elided by HALO), stepping a static `waveduct` frontier requires only an indirect function call into a pre-anchored address—enabling soft real-time step budgets (`step_n`), equal-phase lock-step advancement (`step_phase`), and deterministic SplitMix64 chaos replay (`seed_policy`) within both bare-metal firmware and `consteval` unit proofs.
