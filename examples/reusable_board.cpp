//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

import std;
import waveduct;

extern "C" void waveduct_trap_hook(waveduct::trap_reason reason) noexcept {
  std::println("[waveduct][trap] contract violation (reason={})", static_cast<unsigned>(reason));
}

int main() {
  using namespace waveduct;

  // Open-entry SESE circuit materialized once on the stack (0 heap allocations, stable addresses).
  auto control_stage =
      when(yield() | then([](int sample) { return sample * 2; }),
           yield() | then([](int sample) { return sample + 2; })) |
      route([](int fast_path, int bias_path) { return (fast_path + bias_path >= 14) ? 1 : 0; },
            then([](int a, int b) { return a + b; }),
            then([](int a, int b) { return (a + b) * 10; }));

  static_assert(max_frontier_v<decltype(control_stage)> == 2);

  frontier_for<decltype(control_stage)> runway{};
  int actuator_cmd = 0;

  auto board = materialize(
      std::move(control_stage),
      commit([&](int out) { actuator_cmd = out; }),
      sig<void(int)>{},
      &runway);

  // Feed 3 consecutive control waves, advancing under a strict 1-step soft real-time budget per slice.
  for (int tick_sample : {3, 4, 5}) {
    push(board, tick_sample);
    std::size_t slices = 0;
    while (!runway.empty()) {
      step_n(runway, 1, fifo_policy{});
      ++slices;
    }
    std::println("[tick sample={}] slices={} -> actuator_cmd={}", tick_sample, slices, actuator_cmd);
  }

  return (actuator_cmd == 170) ? 0 : 1;
}
