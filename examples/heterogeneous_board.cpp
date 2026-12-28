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

using ControlEvent = std::variant<int, unsigned>;

} // namespace

int main() {
  using namespace waveduct;

  int actuator_acc = 0;
  int latest_telemetry = 0;

  // Board 1: Lossless Kahn control loop across Isr50k <-> MainLoop <-> DspCore1
  // with chained `match(arm0, arm1)` and orthogonal `EntryCert` + `RWHeadCert`s.
  auto ctrl_board = make_board<std::type_identity<Isr50k(ControlEvent)>>(
      to<MainLoop, 2>() |
      match(then([](int raw) { return raw * 2; }),
            then([](unsigned u) { return static_cast<int>(u) + 1; })) |
      when(to<DspCore1>() | then([](int y) { return y + 4; }) | to<MainLoop>(),
           then([](int y) { return y + 1; })) |
      route([](int a, int b) { return (a > b) ? 0 : 1; },
            then([](int a, int b) { return a + b; }),
            then([](int, int) { return 0; })) |
      to<Isr50k>() |
      then([&](int cmd) { actuator_acc += cmd; }));

  // Board 2: Entry-level `TripleBuffer` sampling board breaking upstream backpressure
  // so high-rate ISR bursts never stall on slow telemetry consumers.
  auto telem_board = make_board<std::type_identity<Isr50k(int)>>(
      to<TelemetryLane, TripleBuffer>() |
      then([&](int snap) { latest_telemetry = snap; }));

  using CtrlBoardT = decltype(ctrl_board);
  std::println("[ctrl_board] sizeof={}B (root={}B) domains={} rw_heads={} cuts={} reg_total={}B",
               sizeof(CtrlBoardT),
               CtrlBoardT::root_bytes,
               CtrlBoardT::domain_count,
               CtrlBoardT::rw_head_domain_count,
               CtrlBoardT::to_node_count,
               CtrlBoardT::register_total_bytes);

  auto [ctrl_entry, isr_cert, main_cert, dsp_cert] =
      ctrl_board.bind_certs<Isr50k, MainLoop, DspCore1>();
  auto [telem_entry, telem_cert] = telem_board.bind_certs<TelemetryLane>();

  std::atomic<bool> stop_dsp{false};
  std::jthread dsp_worker([cert = std::move(dsp_cert), &stop_dsp]() {
    while (true) {
      const std::uint32_t seen = dsp_doorbell.load(std::memory_order_acquire);
      if (cert.conduct_until_quiescent() > 0) continue;
      if (stop_dsp.load(std::memory_order_acquire) && !cert.has_ready()) break;
      dsp_doorbell.wait(seen, std::memory_order_acquire);
    }
  });

  // 2-slot entry `ShiftRegister` absorbs a two-wave ISR burst without stalling:
  // - ControlEvent{2}   -> y = 4  -> (4 + 4)  + (4 + 1)  = 13
  // - ControlEvent{11u} -> y = 12 -> (12 + 4) + (12 + 1) = 29  (13 + 29 = 42)
  ctrl_entry.admit(ControlEvent{2});
  ctrl_entry.admit(ControlEvent{11u});

  for (int i = 1; i <= 21; ++i) {
    telem_entry.admit(i * 2); // Wait-free overwrite; latest snapshot = 42
  }

  std::size_t completed = 0;
  while (completed < 2) {
    main_cert.conduct();
    completed += isr_cert.conduct();
    std::this_thread::yield();
  }
  telem_cert.conduct();

  stop_dsp.store(true, std::memory_order_release);
  wake_dsp_core();
  dsp_worker.join();

  std::println("[result] actuator_acc={} latest_telemetry={}", actuator_acc, latest_telemetry);
  return (actuator_acc == 42 && latest_telemetry == 42) ? 0 : 1;
}
