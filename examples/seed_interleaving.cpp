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
  using trace_t = std::array<int, 4>;

  auto run_with = [](auto&& runner) {
    trace_t trace{};
    std::size_t pos = 0;
    auto graph =
        admit(10) |
        when(yield() | then([&](int x) { trace[pos++] = 11; return x * 2; }) |
                 yield() | then([&](int x) { trace[pos++] = 12; return x + 1; }),
             yield() | then([&](int x) { trace[pos++] = 21; return x * 2; }) |
                 yield() | then([&](int x) { trace[pos++] = 22; return x + 1; })) |
        then([](int a, int b) { return a + b; });

    static_assert(max_frontier_v<decltype(graph)> == 2);
    int result = runner(std::move(graph));
    return std::pair{result, trace};
  };

  auto [r_direct, t_direct] = run_with([](auto g) { return eval(std::move(g)); });
  std::println("[direct / zero-byte yield] result={} trace={}", r_direct, t_direct);

  auto [r_fifo, t_fifo] = run_with([](auto g) { return eval(std::move(g), fifo_policy{}); });
  std::println("[frontier / fifo_policy  ] result={} trace={}", r_fifo, t_fifo);

  for (std::uint64_t seed : {1ULL, 2ULL, 7ULL}) {
    auto [r1, t1] = run_with([seed](auto g) { return eval(std::move(g), seed_policy{seed}); });
    auto [r2, t2] = run_with([seed](auto g) { return eval(std::move(g), seed_policy{seed}); });
    std::println("[frontier / seed={:<2}      ] result={} trace={} (replay_exact={})",
                 seed, r1, t1, t1 == t2);
    if (r1 != 42 || t1 != t2) return 1;
  }

  return (r_direct == 42 && r_fifo == 42) ? 0 : 1;
}
