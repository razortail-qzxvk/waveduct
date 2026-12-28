//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

import std;
import waveduct;

extern "C" void waveduct_trap_hook(waveduct::TrapReason reason) noexcept {
  std::println("[waveduct][trap] contract violation (reason={})", static_cast<unsigned>(reason));
}

namespace {

constinit std::atomic<std::uint32_t> worker_doorbell{0};
void ring_worker_doorbell() noexcept {
  worker_doorbell.fetch_add(1u, std::memory_order_release);
}

// Unified single-core (`core = 0`) stream coordinates:
// - Cross-thread edges (`UrgentIsr` / `SensorThread` -> `Worker::lane<K>`) deduce `same_core`
//   (0 hardware bus barriers, compact 1-byte alignment, automatic doorbell notification).
// - Self-fed periodic edges (`Worker` -> `Worker::lane<K>`) do NOT evaporate (`LaneId != 0`)
//   while deducing `single_thread` (0 atomics, compile-time suppression of self-doorbells).
using Worker = waveduct::Domain<{.core = 0, .thread = 0, .notify = &ring_worker_doorbell}>;
using UrgentIsr = waveduct::Domain<{.core = 0, .thread = 1}>;
using SensorThread = waveduct::Domain<{.core = 0, .thread = 2}>;

using UrgentLane = Worker::lane<1>;
using SampleLane = Worker::lane<2>;
using PacedRefreshLane = Worker::lane<3>;
using PacedAuditLane = Worker::lane<4>;

struct EmergencyStop {};
struct SetTarget {
  int target;
};
using UrgentCmd = std::variant<EmergencyStop, SetTarget>;

struct RefreshSlice {
  std::uint32_t epoch;
  int target;
};

} // namespace

int main() {
  using namespace waveduct;

  worker_doorbell.store(0u, std::memory_order_relaxed);
  std::uint32_t active_epoch = 1u;
  int current_target = 5;
  int latest_pressure = 0;
  int committed_score = 0;
  int aborted_slices = 0;

  // Track A (coupled to external `EntryCert`, `same_core` SPSC):
  auto urgent_board = make_board<std::type_identity<UrgentIsr(UrgentCmd)>>(
      to<UrgentLane, 4>() |
      match(then([&](EmergencyStop) {
              ++active_epoch;
              current_target = 0;
            }),
            then([&](SetTarget cmd) {
              current_target = cmd.target;
              committed_score += cmd.target;
            })));

  auto sample_board = make_board<std::type_identity<SensorThread(int)>>(
      to<SampleLane, TripleBuffer>() |
      then([&](int snap) { latest_pressure = snap; }));

  // Track B (coupled to host tick `conduct(1)`, `Worker -> Worker::lane<K>` `single_thread`):
  auto epoch_ok = [&](const RefreshSlice& s) { return (s.epoch == active_epoch) ? 0 : 1; };
  auto on_abort = then([&](RefreshSlice) { ++aborted_slices; });
  auto part3 = route(epoch_ok, then([&](RefreshSlice s) { committed_score += s.target; }), on_abort);
  auto part2_3 = then([&](RefreshSlice s) {
                   committed_score += s.target;
                   return s;
                 }) |
                 yield() | part3;

  auto paced_refresh_board = make_board<std::type_identity<Worker()>>(
      to<PacedRefreshLane, 1>() |
      then([&]() { return RefreshSlice{active_epoch, current_target}; }) |
      yield() |
      route(epoch_ok, part2_3, on_abort));

  auto paced_audit_board = make_board<std::type_identity<Worker()>>(
      to<PacedAuditLane, 1>() |
      then([&]() {
        const int mask = eval<Worker>(
            when(then([](const int& p) { return (p > 100) ? 4 : 0; }),
                 then([](const int& p) { return (p > 0) ? 2 : 0; })) |
                then([](int a, int b) { return a | b; }),
            latest_pressure);
        committed_score += mask;
      }));

  auto [urgent_entry, urgent_head] = urgent_board.bind_certs<UrgentLane>();
  auto [sample_entry, sample_head] = sample_board.bind_certs<SampleLane>();
  auto [refresh_entry, refresh_head] = paced_refresh_board.bind_certs<PacedRefreshLane>();
  auto [audit_entry, audit_head] = paced_audit_board.bind_certs<PacedAuditLane>();

  auto async_head = make_rw_head<Quotas<4, 1>>(std::move(urgent_head), std::move(sample_head));
  auto paced_head = make_rw_head<Quotas<3, 1>>(std::move(refresh_head), std::move(audit_head));

  // 3 cross-thread sensor snapshots (overwrite -> 120) + 1 SetTarget{6} -> 4 doorbell rings
  for (int i = 1; i <= 3; ++i) sample_entry.admit(i * 40);
  urgent_entry.admit(UrgentCmd{SetTarget{6}});
  (void)async_head.conduct(4);

  // Start a 4-tick macro-cycle (`Quotas<3, 1>`): audit(+6) -> refresh slice 1 -> refresh slice 2 (+6)
  (void)refresh_entry.try_admit();
  (void)audit_entry.try_admit();
  for (int tick = 0; tick < 3; ++tick) (void)paced_head.conduct(1);

  // Urgent E-stop preempts mid-`yield()` (+1 ring) and bumps `active_epoch = 2`, followed by SetTarget{6} (+1 ring)
  urgent_entry.admit(UrgentCmd{EmergencyStop{}});
  urgent_entry.admit(UrgentCmd{SetTarget{6}});
  (void)async_head.conduct(4);

  // Next paced quantum wakes stale slice from `yield()` #2 and drains it in O(1) via `route`
  (void)paced_head.conduct(1);

  // Fresh 4-tick macro-cycle under epoch 2: audit(+6) + full 3-slice refresh (+6 + 6 = +12) -> total = 42
  (void)refresh_entry.try_admit();
  (void)audit_entry.try_admit();
  for (int tick = 0; tick < 4; ++tick) (void)paced_head.conduct(1);

  const std::uint32_t rings = worker_doorbell.load(std::memory_order_acquire);
  std::println("[same_core_dual_track] score={} aborts={} cross_thread_rings={} (0 self-rings)",
               committed_score,
               aborted_slices,
               rings);
  return (committed_score == 42 && aborted_slices == 1 && rings == 6u) ? 0 : 1;
}
