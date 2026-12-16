//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:frontier;
import std;
import :core;

// clang-format off

export namespace waveduct {

// ============================================================================
// 1. Host Wavefront Runway (`frontier`)
// - Lives on the sequential host side; never participates in `|` / `when` / `route`
//   graph composition as a dataflow node.
// - Backed by a fixed-size inline `std::array<frontier_task, Capacity>` with zero heap allocation.
// - Exposes `enqueue` to suspended graph nodes (`yield`) and `step_at(idx)` to host drivers.
// ============================================================================

struct frontier_task {
  void (*resume)(void*) = nullptr;
  void* self = nullptr;
};

[[noreturn]] inline void frontier_trap() noexcept {
  std::abort();
}

template <std::size_t Capacity>
  requires(Capacity >= 1)
struct frontier {
  static constexpr std::size_t capacity = Capacity;

  std::array<frontier_task, Capacity> tasks_{};
  std::size_t count_{0};

  constexpr frontier() = default;
  frontier(const frontier&) = delete;
  frontier(frontier&&) = delete;
  frontier& operator=(const frontier&) = delete;
  frontier& operator=(frontier&&) = delete;

  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return count_; }

  // Narrow submission port invoked by wavefront suspension nodes (e.g. `yield_bound`).
  constexpr void enqueue(frontier_task task) {
    if (count_ >= Capacity) frontier_trap();
    tasks_[count_++] = task;
  }

  // Order-preserving single-step primitive: pops the `idx`-th active head, advances
  // one segment, and returns immediately to unwind the host call stack.
  constexpr void step_at(std::size_t idx) {
    if (idx >= count_) frontier_trap();
    const auto task = tasks_[idx];
    for (std::size_t i = idx; i + 1 < count_; ++i) {
      tasks_[i] = tasks_[i + 1];
    }
    --count_;
    task.resume(task.self);
  }
};

// Automatically sizes a `frontier` from the compile-time `W_max` sum of one or more static graphs.
template <typename... Graphs>
  requires(sizeof...(Graphs) >= 1)
using frontier_for = frontier<(max_frontier_v<Graphs> + ...)>;

// ============================================================================
// 2. Wavefront Selection Policies: `(Width) -> Index`
// ============================================================================

// Depth-first progression (selects the most recently enqueued wavefront head).
struct lifo_policy {
  constexpr std::size_t operator()(std::size_t width) const noexcept {
    return width - 1;
  }
};

// Breadth-first progression (selects the earliest enqueued wavefront head).
struct fifo_policy {
  constexpr std::size_t operator()(std::size_t) const noexcept {
    return 0;
  }
};

// Deterministic chaos interleaving via pure SplitMix64 state transitions
// (bit-exact reproducibility across platforms and `consteval` contexts).
struct seed_policy {
  std::uint64_t state;

  constexpr explicit seed_policy(std::uint64_t seed) noexcept : state(seed) {}

  constexpr std::uint64_t next_u64() noexcept {
    state += 0x9e3779b97f4a7c15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31U);
  }

  constexpr std::size_t operator()(std::size_t width) noexcept {
    return static_cast<std::size_t>(next_u64() % static_cast<std::uint64_t>(width));
  }
};

// ============================================================================
// 3. Host Stepping Drivers: Budgeted / Phase-Locked / Full Drain
// ============================================================================

// Soft real-time budgeted stepping: advances at most `budget` steps before returning control.
template <std::size_t Cap, typename Policy = fifo_policy>
constexpr std::size_t step_n(frontier<Cap>& f, std::size_t budget, Policy&& policy = {}) {
  std::size_t done = 0;
  while (done < budget && !f.empty()) {
    const auto idx = policy(f.size());
    f.step_at(idx);
    ++done;
  }
  return done;
}

// Phase-locked stepping: snapshots current frontier width `m` and advances strictly those `m` heads.
template <std::size_t Cap>
constexpr std::size_t step_phase(frontier<Cap>& f) {
  return step_n(f, f.size(), fifo_policy{});
}

// Advances the frontier until all active wavefront heads have drained.
template <std::size_t Cap, typename Policy = fifo_policy>
constexpr std::size_t drain(frontier<Cap>& f, Policy&& policy = {}) {
  std::size_t steps = 0;
  while (!f.empty()) {
    const auto idx = policy(f.size());
    f.step_at(idx);
    ++steps;
  }
  return steps;
}

} // namespace waveduct
