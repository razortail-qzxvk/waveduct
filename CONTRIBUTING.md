# Contributing & Project Governance

`waveduct` is an opinionated concurrency primitive library driven by real-world industrial control and bare-metal/RTOS embedded engineering requirements. It is **not** a general-purpose asynchronous framework or a community feature wishlist.

## What We Welcome

High-signal technical reports and discussions are warmly appreciated, specifically:

- **Lifecycle & State-Frame Bugs**: Lifetime edge cases across multi-wave board reuse, subtle value-category or aliasing defects, and undefined behavior caught by `consteval` or sanitizers.
- **Compiler & Codegen Regressions**: Unexpected stack bloat, missed inlining/RVO, or C++26 module frontend issues on Clang/LLVM (`llvm-mingw`, ATfE, or upstream LLVM).
- **Isomorphic Boundary Discussions**: Architectural insights around explicit physical boundary nodes (ISR, DMA, and heterogeneous AMP core links) that preserve the zero-allocation core invariants.

When filing a bug report, please include your exact compiler version (`clang++ --version`), CMake version, target triple, and a minimal self-contained reproduction (ideally as a `consteval` or sanitizer test).

## What We Politely Decline

To keep the core model uncompromisingly deterministic and embedded-friendly, feature requests or pull requests that introduce any of the following will be declined:

- Dynamic heap allocations (`new`, `std::function`, reference-counted shared state, or dynamic task queues).
- Runtime graph topology mutation (adding, removing, or rewiring nodes after `materialize`).
- Implicit synchronization taxes (hidden mutexes, implicit `std::atomic` barriers inside single-core primitives, or runtime cancellation token machinery in the core frame).
- Exception-unwinding rollback machinery inside core state frames.

## Pre-1.0 API Policy

Until `waveduct` has completed full field validation across bare-metal control loops, RTOS environments, and heterogeneous multi-core targets and reaches `v1.0.0`, the author retains full freedom to refactor or replace any public API in pursuit of model purity.

## License

By submitting a contribution, you agree that your contribution will be licensed under **`Apache-2.0 WITH LLVM-exception`**, matching the rest of the repository.
