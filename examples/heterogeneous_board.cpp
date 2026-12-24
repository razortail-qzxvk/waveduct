//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

import std;
import waveduct;

extern "C" void waveduct_trap_hook(waveduct::TrapReason reason) noexcept {
  std::println("[waveduct][trap] contract violation (reason={})", static_cast<unsigned>(reason));
}

namespace {

constinit std::atomic<std::uint32_t> dsp_doorbell{0};
void wake_dsp_core() noexcept {
  dsp_doorbell.fetch_add(1, std::memory_order_release);
  dsp_doorbell.notify_one();
}

using MainLoop = waveduct::Domain<{.core = 0, .thread = 0}>;
using TelemetryLane = MainLoop::lane<1>;
using Isr50k = waveduct::Domain<{.core = 0, .thread = 1}>;
using DspCore1 = waveduct::Domain<{.core = 1, .notify = &wake_dsp_core}>;

} // namespace

int main() {
  using namespace waveduct;

  int actuator_acc = 0;
  int latest_telemetry = 0;

  // Heterogeneous multi-domain SESE circuit board:
  // - `ShiftRegister` edges preserve lossless Kahn backpressure along the control loop.
  // - `TripleBuffer` edge samples the latest snapshot for `TelemetryLane` without backpressure.
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      then([](int raw) { return raw + 1; }) |
      to<DspCore1, 2>() |
      then([](int x) { return x * 2; }) |
      to<MainLoop>() |
      when(to<DspCore1>() | then([](int y) { return y + 4; }) | to<MainLoop>(),
           to<TelemetryLane, TripleBuffer>() |
               then([&](int y) { latest_telemetry = y; }) |
               to<MainLoop>(),
           then([](int y) { return y + 1; })) |
      route([](int a, int b) { return (a > b) ? 0 : 1; },
            then([](int a, int b) { return a + b; }),
            then([](int, int) { return 0; })) |
      to<Isr50k>() |
      then([&](int cmd) { actuator_acc += cmd; }));

  using BoardT = decltype(board);
  std::println("[board] domains={} cuts={} root={}B register_payload={}B register_total={}B",
               BoardT::domain_count,
               BoardT::to_node_count,
               BoardT::root_bytes,
               BoardT::register_payload_bytes,
               BoardT::register_total_bytes);

  auto [isr_cert, main_cert, telem_cert, dsp_cert] =
      board.bind_certs<Isr50k, MainLoop, TelemetryLane, DspCore1>();

  std::atomic<bool> stop_dsp{false};
  std::jthread dsp_worker([cert = std::move(dsp_cert), &stop_dsp]() {
    while (true) {
      const std::uint32_t seen = dsp_doorbell.load(std::memory_order_acquire);
      if (cert.conduct_until_quiescent() > 0) continue;
      if (stop_dsp.load(std::memory_order_acquire) && !cert.has_ready()) break;
      dsp_doorbell.wait(seen, std::memory_order_acquire);
    }
  });

  // 2-slot entry `ShiftRegister` absorbs a two-wave ISR burst (1 -> 13, 5 -> 29; sum = 42).
  isr_cert.admit(1);
  isr_cert.admit(5);

  std::size_t completed = 0;
  while (completed < 2) {
    main_cert.conduct();
    telem_cert.conduct();
    completed += isr_cert.conduct();
    std::this_thread::yield();
  }

  stop_dsp.store(true, std::memory_order_release);
  wake_dsp_core();
  dsp_worker.join();

  std::println("[result] actuator_acc={} latest_telemetry={}", actuator_acc, latest_telemetry);
  return (actuator_acc == 42 && latest_telemetry == 12) ? 0 : 1;
}
