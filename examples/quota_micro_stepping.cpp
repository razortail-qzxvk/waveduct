//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

import std;
import waveduct;

extern "C" void waveduct_trap_hook(waveduct::TrapReason reason) noexcept {
  std::println("[waveduct][trap] contract violation (reason={})", static_cast<unsigned>(reason));
}

namespace {

using Isr50k = waveduct::Domain<{.core = 0, .thread = 1}>;
using MainLoop = waveduct::Domain<{.core = 0, .thread = 0}>;
using FastLane = MainLoop::lane<1>;
using SlowLane = MainLoop::lane<2>;

} // namespace

int main() {
  using namespace waveduct;

  std::array<int, 12> trace{};
  std::size_t pos = 0;
  int accum = 0;

  // Two independent boards sharing the same physical main-loop thread across logical lanes:
  // - `FastLane` executes single-step fast control updates (tag 10).
  // - `SlowLane` slices a multi-stage calibration task with intra-domain `yield()` cuts (21 -> 22 -> 23).
  auto fast_board = make_board<std::type_identity<Isr50k(int)>>(
      to<FastLane, 8>() | then([&](int x) {
        trace[pos++] = 10;
        accum += x;
      }));

  auto slow_board = make_board<std::type_identity<Isr50k(int)>>(
      to<SlowLane, 4>() |
      then([&](int x) {
        trace[pos++] = 21;
        return x + 1;
      }) |
      yield() |
      then([&](int x) {
        trace[pos++] = 22;
        return x * 2;
      }) |
      yield() |
      then([&](int x) {
        trace[pos++] = 23;
        accum += x;
      }));

  // Pure source `Isr50k` has no incoming `ToFrame`, so `bind_certs` returns `[EntryCert, RWHeadCert]`.
  auto [fast_entry, fast_cert] = fast_board.bind_certs<FastLane>();
  auto [slow_entry, slow_cert] = slow_board.bind_certs<SlowLane>();

  // 2:1 cooperative quota multiplexer (`Quotas<2, 1>`, equivalent to `Strides<1, 2>`).
  auto main_head = make_rw_head<Quotas<2, 1>>(std::move(fast_cert), std::move(slow_cert));

  for (int i = 0; i < 6; ++i) fast_entry.admit(2); // 6 * 2 = 12
  slow_entry.admit(5);                             // (5 + 1) * 2 = 12
  slow_entry.admit(8);                             // (8 + 1) * 2 = 18 -> total = 42

  std::size_t slices = 0;
  while (main_head.has_ready()) {
    slices += main_head.conduct(1);
  }

  std::println("[Quotas<2, 1>] slices={} accum={} trace={}", slices, accum, trace);
  return (slices == 12 && accum == 42) ? 0 : 1;
}
