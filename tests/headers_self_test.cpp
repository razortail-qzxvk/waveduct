//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

// Pure C++23 header-only formal verification & runtime self-test suite
// (GCC 14.3+ / Clang 19+, compatible with `-fno-exceptions -fno-rtti` and
// freestanding cross-compilers without `<thread>`).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include <waveduct/waveduct.hpp>

extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept {}

namespace {

// ============================================================================
// Part A: Standalone Foundation Substrates (`ShiftRegister`, `TripleBuffer`, `CooldownArbiter`)
// ============================================================================

constexpr bool test_standalone_registers_and_arbiter() {
  struct move_only_word {
    int v;
    constexpr explicit move_only_word(int x) noexcept : v(x) {}
    move_only_word(const move_only_word&) = delete;
    constexpr move_only_word(move_only_word&&) noexcept = default;
  };

  using local_4_t = ShiftRegister<shift_register::slot<int>, shift_register::same_core>;
  using cross_4_t = ShiftRegister<shift_register::slot<int>, shift_register::cross_core>;
  static_assert(local_4_t::total_bytes() == 20 && cross_4_t::total_bytes() == 384);

  ShiftRegister<shift_register::slot<move_only_word>, shift_register::same_core> reg{};
  reg.push_slot(move_only_word{10});
  reg.push_slot(move_only_word{32});
  int sr_acc = std::get<0>(reg.pop_slot()).v + std::get<0>(reg.pop_slot()).v;
  if (sr_acc != 42 || reg.is_valid()) return false;

  using tb_cross_t = TripleBuffer<shift_register::slot<int>, shift_register::cross_core>;
  static_assert(tb_cross_t::total_bytes() == 768);
  TripleBuffer<shift_register::slot<move_only_word>, shift_register::same_core> tb{};
  for (int i = 1; i <= 21; ++i) {
    tb.push_slot(move_only_word{i * 2});
  }
  if (std::get<0>(tb.pop_slot()).v != 42 || tb.is_valid()) return false;

  static_assert(cooldown_arbiter::valid_arbiter<Strides<1, 4>> && cooldown_arbiter::valid_arbiter<Quotas<4, 1>>);
  static_assert(Quotas<4, 1>::strides == Strides<1, 4>::strides);
  Quotas<3, 2> q32{};
  constexpr std::array<bool, 2> both_ready{true, true};
  constexpr std::array<std::size_t, 5> expected_3_2{1, 0, 0, 1, 0};
  for (std::size_t step = 0; step < 5; ++step) {
    const auto w = q32.try_pick(both_ready);
    if (!w || *w != expected_3_2[step]) return false;
  }
  return true;
}

// ============================================================================
// Part B: Full Three-Dimensional `waveduct` Kernel Proofs & Chaos Verification
// ============================================================================

using namespace waveduct;

using MainLoop = Domain<{.core = 0, .thread = 0}>;
using SlowMainLane = MainLoop::lane<1>;
using Isr50k = Domain<{.core = 0, .thread = 1}>;
using DspCore1 = Domain<{.core = 1}>;
using DspCore2 = Domain<{.core = 2}>;
using UnusedDomain = Domain<{.core = 9}>;

template <typename Cert, typename... Args>
concept CertCanAdmit = requires(const Cert& cert, Args&&... args) {
  cert.admit(std::forward<Args>(args)...);
};

template <typename Cert>
concept CertCanConduct = requires(const Cert& cert) {
  cert.conduct();
};

template <typename Ref>
concept RefExposesRawFrame = requires(const Ref& ref) {
  ref.frame();
};

template <typename BoardType, typename... Ds>
concept CanBindCerts = requires(BoardType& b) {
  b.template bind_certs<Ds...>();
};

template <shift_register::valid_slot, shift_register::valid_policy, shift_register::valid_trap>
struct Bogus3Reg {};

template <typename Dest, template <shift_register::valid_slot, shift_register::valid_policy, shift_register::valid_trap> class Reg>
concept CanSelect3ArgTo = requires {
  to<Dest, Reg>();
};

template <typename Dest, std::size_t Cap>
concept CanSelectCapTo = requires {
  to<Dest, Cap>();
};

template <typename Arbiter, typename... Certs>
concept CanMakeRWHead = requires(Certs... cs) {
  make_rw_head<Arbiter>(std::move(cs)...);
};

template <std::size_t... Qs>
concept ValidQuotasSpec = requires { typename Quotas<Qs...>; };

template <std::size_t... Ss>
concept ValidStridesSpec = requires { typename Strides<Ss...>; };

constexpr bool test_monochrome_primitives_and_match() {
  using Core0 = Domain<{}>;
  static_assert(ValidDomain<Core0> && ValidDomain<Core0::lane<1>>);
  static_assert(std::same_as<Core0, Core0::lane<0>> && !std::same_as<Core0, Core0::lane<1>>);

  auto s1 = then([](int x) { return x * 2; });
  auto s2 = then([](int x) { return x + 1; });
  auto s3 = then([](int x) { return x + 2; });
  static_assert(std::same_as<decltype((s1 | s2) | s3), decltype(s1 | (s2 | s3))>);
  static_assert(!CanCouple<decltype(s1 | s2 | s3), std::type_identity<Core0()>>);
  static_assert(CanCouple<decltype(s1 | s2 | s3), std::type_identity<Core0(int)>>);

  int x = 19;
  bool flag = false;
  eval<Core0>(then([](int& a) -> int& { return a += 2; }) |
                  then([](int& a) { a *= 2; }) |
                  then([&]() { flag = true; }),
              x);
  if (!flag || x != 42) return false;

  auto ptr = eval<Core0>(to<Core0>() | then([](int v) { return std::make_unique<int>(v * 2); }), 21);
  if (!ptr || *ptr != 42) return false;

  struct ScaleCmd {
    int factor;
    std::unique_ptr<int> payload;
  };
  struct ErrorCmd {
    int fallback;
  };
  using CmdVar = std::variant<ScaleCmd, ErrorCmd>;

  auto selector = [](int raw) -> CmdVar {
    if (raw > 0) return ScaleCmd{2, std::make_unique<int>(raw)};
    return ErrorCmd{20};
  };
  auto cmd_graph = match(
      selector,
      then([](ScaleCmd cmd) { return cmd.factor * (*cmd.payload) + 2; }),
      then([](ErrorCmd err) { return err.fallback; }));

  auto direct_match = match(
      then([](ScaleCmd cmd) { return cmd.factor * (*cmd.payload) + 2; }),
      then([](ErrorCmd err) { return err.fallback; }));

  int chained_acc = 0;
  auto direct_frame = materialize(
      direct_match | then([&](int out) { chained_acc += out; }),
      detail::EndSink{},
      std::type_identity<Core0(CmdVar)>{});
  static_assert(sizeof(direct_frame) == 3 * sizeof(void*));
  push(direct_frame, CmdVar{ScaleCmd{4, std::make_unique<int>(5)}});
  push(direct_frame, CmdVar{ErrorCmd{20}});

  if (eval<Core0>(cmd_graph, 10) + eval<Core0>(cmd_graph, -1) != 42) return false;
  if (chained_acc != 42) return false;

  auto cut_roundtrip = to<DspCore1>() | then([](int v) { return v; }) | to<Core0>();
  auto cut_yield = yield() | then([](int v) { return v * 2; });
  static_assert(!Evaluable<Core0, decltype(cut_roundtrip), int>);
  static_assert(!Evaluable<Core0, decltype(cut_yield), int>);
  return true;
}

constexpr bool test_sese_algebra_and_domain_conservation() {
  int routed_sum = 0;
  auto factored_route_board = make_board<std::type_identity<Isr50k(int)>>(
      route([](int x) { return (x >= 10) ? 0 : 1; },
            then([](int x) { return x * 3; }),
            to<MainLoop>() | then([](int x) { return x + 9; }) | to<Isr50k>()) |
      to<DspCore1>() |
      then([&](int y) { routed_sum += y; }));

  using FactoredBoard = decltype(factored_route_board);
  static_assert(sizeof(FactoredBoard) == FactoredBoard::root_bytes);
  static_assert(FactoredBoard::to_node_count == 3 && FactoredBoard::rw_head_domain_count == 3);
  static_assert(FactoredBoard::register_payload_bytes == 3 * (4 * sizeof(int)));
  static_assert(FactoredBoard::register_total_bytes == 20 + 20 + 384);

  auto [f_entry, f_isr, f_main, f_dsp] = factored_route_board.bind_certs<Isr50k, MainLoop, DspCore1>();
  f_entry.admit(10);
  if (f_dsp.conduct() != 1 || routed_sum != 30) return false;

  f_entry.admit(3);
  if (f_main.conduct() != 1 || f_isr.conduct() != 1 || f_dsp.conduct() != 1) return false;
  return routed_sum == 42;
}

constexpr bool test_value_register_boundaries_and_explicit_handles() {
  struct ImmovableWs {
    std::array<int, 50> samples{};
    int result{0};
    constexpr ImmovableWs() = default;
    ImmovableWs(const ImmovableWs&) = delete;
    ImmovableWs(ImmovableWs&&) = delete;
  };

  auto bad_heap_to = to<DspCore1>() | then([](std::unique_ptr<int>) {});
  auto bad_big_to = to<DspCore1>() | then([](std::array<int, 50>) {});
  auto bad_mut_ref_to = to<DspCore1>() | then([](int) {});
  static_assert(!CanMakeBoard<std::type_identity<Isr50k(std::unique_ptr<int>)>, decltype(bad_heap_to)>);
  static_assert(!CanMakeBoard<std::type_identity<Isr50k(std::array<int, 50>)>, decltype(bad_big_to)>);
  static_assert(!CanMakeBoard<std::type_identity<Isr50k(int&)>, decltype(bad_mut_ref_to)>);

  int completed_sum = 0;
  auto pingpong_board = make_board<std::type_identity<Isr50k(ImmovableWs*)>>(
      to<MainLoop, 2>() |
      then([](ImmovableWs* ws) {
        ws->samples[1] = ws->samples[0] + 5;
        return ws;
      }) |
      to<DspCore1, 2>() |
      then([](ImmovableWs* ws) {
        ws->result = ws->samples[1] * 2;
        return ws;
      }) |
      to<Isr50k, 2>() |
      then([&](ImmovableWs* ws) {
        completed_sum += ws->result;
      }));

  ImmovableWs buf_a{};
  ImmovableWs buf_b{};
  buf_a.samples[0] = 4;
  buf_b.samples[0] = 7;

  auto [p_entry, p_isr, p_main, p_dsp] = pingpong_board.bind_certs<Isr50k, MainLoop, DspCore1>();
  p_entry.admit(&buf_a);
  p_entry.admit(&buf_b);
  if (p_main.conduct(1) != 1 || p_dsp.conduct(1) != 1) return false;
  if (p_main.conduct(1) != 1 || p_dsp.conduct(1) != 1) return false;
  if (p_isr.conduct(2) != 2) return false;
  return completed_sum == 42 && buf_a.result == 18 && buf_b.result == 24;
}

constexpr bool test_queue_elasticity_and_sese_single_wave_fifo() {
  std::array<int, 2> fifo_out{};
  std::size_t out_pos = 0;

  auto strict_fifo_route = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop, 2>() |
      route([](int x) { return (x == 10) ? 1 : 0; },
            then([](int x) { return x * 2; }),
            to<DspCore1, 1>() |
                then([](int x) { return x * 3; }) |
                to<DspCore2, 1>() |
                then([](int y) { return y; }) |
                to<MainLoop, 1>()) |
      to<Isr50k, 2>() |
      then([&](int z) { fifo_out[out_pos++] = z; }));

  auto [f_entry, f_isr, f_main, f_dsp1, f_dsp2] = strict_fifo_route.bind_certs<Isr50k, MainLoop, DspCore1, DspCore2>();
  f_entry.admit(10);
  f_entry.admit(6);

  if (f_main.conduct() != 1 || f_dsp1.conduct() != 1 || f_main.conduct() != 0) return false;
  if (f_dsp2.conduct() != 1 || f_main.conduct() != 2 || f_isr.conduct(2) != 2) return false;
  return out_pos == 2 && fifo_out[0] == 30 && fifo_out[1] == 12;
}

constexpr bool test_rw_head_certs_budget_and_tail_reentry() {
  int acc = 0;
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop>() |
      then([](int x) { return x + 3; }) |
      to<DspCore1>() |
      then([&](int y) { acc += y * 2; }));

  using BoardT = decltype(board);
  static_assert(sizeof(BoardT) == BoardT::root_bytes);
  static_assert(!CanBindCerts<BoardT, Isr50k, MainLoop, DspCore1>);
  static_assert(CanBindCerts<BoardT, MainLoop, DspCore1>);

  auto cut_free_board = make_board<std::type_identity<MainLoop(int)>>(then([](int) {}));
  [[maybe_unused]] auto [cut_free_entry] = cut_free_board.bind_certs<>();

  auto [c_isr, c_main, c_dsp] = board.bind_certs<MainLoop, DspCore1>();
  static_assert(CertCanAdmit<decltype(c_isr), int> && !CertCanConduct<decltype(c_isr)>);
  static_assert(!CertCanAdmit<decltype(c_main), int> && CertCanConduct<decltype(c_main)>);
  static_assert(!RefExposesRawFrame<decltype(c_main.to_frame_refs().template at<0>())>);

  c_isr.admit(1);
  c_isr.admit(4);
  c_isr.admit(7);
  if (c_main.conduct(2) != 2 || c_dsp.conduct(1) != 1 || acc != 8) return false;
  if (c_main.conduct_until_quiescent() != 1 || c_dsp.conduct_until_quiescent() != 2 || acc != 42) return false;

  int tail_acc = 0;
  int round = 0;
  struct ReentryHook {
    constexpr virtual ~ReentryHook() = default;
    constexpr virtual void fire(int) const = 0;
  };
  const ReentryHook* hook = nullptr;

  auto reentry_board = make_board<std::type_identity<MainLoop(int)>>(
      route([](int x) { return x & 1; },
            then([](int x) { return x * 2; }),
            to<DspCore1>() | then([](int x) { return x * 2; }) | to<MainLoop>()) |
      when(to<DspCore1>() | then([](int y) { return y; }) | to<MainLoop>(),
           then([](int) {})) |
      then([&](int z) {
        tail_acc += z;
        if (round < 2) {
          ++round;
          hook->fire(7);
        }
      }));

  auto [r_entry, r_main, r_dsp] = reentry_board.bind_certs<MainLoop, DspCore1>();
  struct BoundHook final : ReentryHook {
    decltype(r_entry)* cert;
    constexpr explicit BoundHook(decltype(r_entry)* c) noexcept : cert(c) {}
    constexpr void fire(int v) const override { cert->admit(v); }
  } bound_hook{std::addressof(r_entry)};
  hook = std::addressof(bound_hook);

  r_entry.admit(7);
  while (r_dsp.conduct() + r_main.conduct() > 0) {}
  return tail_acc == 42 && round == 2;
}

struct SplitMix64 {
  std::uint64_t state;
  constexpr explicit SplitMix64(std::uint64_t seed) noexcept : state(seed) {}

  constexpr std::uint64_t next() noexcept {
    state += 0x9e3779b97f4a7c15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31U);
  }
};

template <typename BoardType>
consteval bool chaos_drive_until_quiescent(BoardType& board, std::uint64_t seed) {
  SplitMix64 rng{seed};
  auto sigma = board.all_to_frame_refs();
  constexpr std::size_t M = decltype(sigma)::size;

  while (true) {
    std::array<std::size_t, M> ready_indices{};
    std::size_t ready_n = 0;

    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      ((sigma.template at<Is>().ready() ? (ready_indices[ready_n++] = Is, 0uz) : 0uz), ...);
    }(std::make_index_sequence<M>{});

    if (ready_n == 0) return true;

    const std::size_t pick = ready_indices[static_cast<std::size_t>(rng.next() % ready_n)];
    bool fired = false;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      const bool matched = ((Is == pick ? (fired = sigma.template at<Is>().conduct(), true) : false) || ...);
      if (!matched) fired = false;
    }(std::make_index_sequence<M>{});
    if (!fired) return false;
  }
}

consteval bool test_consteval_multithread_chaos_verification() {
  for (std::uint64_t s = 0; s < 16; ++s) {
    int result = 0;
    auto board = make_board<std::type_identity<Isr50k(int)>>(
        to<MainLoop, 2>() |
        when(to<DspCore1>() | then([](int x) { return x * 2 + 1; }) | to<MainLoop>(),
             to<DspCore2>() | then([](int x) { return x * 2 + 1; }) | to<MainLoop>()) |
        route([](int a, int b) { return (a + b == 42) ? 0 : 1; },
              then([](int a, int b) { return a + b; }),
              then([](int, int) { return -1; })) |
        to<Isr50k>() |
        then([&](int v) { result = v; }));

    [[maybe_unused]] auto [c_entry, c_isr, c_main, c_dsp1, c_dsp2] = board.bind_certs<Isr50k, MainLoop, DspCore1, DspCore2>();
    c_entry.admit(10);
    if (!chaos_drive_until_quiescent(board, s) || result != 42) return false;
  }

  struct SensorFrame {
    int seq;
    int checksum;
  };
  for (std::uint64_t seed_val = 0; seed_val < 16; ++seed_val) {
    SplitMix64 rng{seed_val};
    int last_seq = 0;
    bool torn = false;

    auto frame_board = make_board<std::type_identity<Isr50k(SensorFrame)>>(
        to<DspCore1, TripleBuffer>() |
        then([](SensorFrame f) { return SensorFrame{f.seq, f.checksum + 1}; }) |
        to<MainLoop, TripleBuffer>() |
        then([&](SensorFrame f) {
          if (f.checksum != f.seq * 10 + 1 || f.seq <= last_seq) torn = true;
          last_seq = f.seq;
        }));

    auto [f_isr, f_dsp, f_main] = frame_board.bind_certs<DspCore1, MainLoop>();
    for (int step = 1; step <= 21; ++step) {
      f_isr.admit(SensorFrame{step * 2, step * 20});
      if ((rng.next() & 1ULL) != 0ULL) f_dsp.conduct();
      if ((rng.next() & 1ULL) != 0ULL) f_main.conduct();
    }
    if (!chaos_drive_until_quiescent(frame_board, seed_val) || torn || last_seq != 42) return false;
  }

  using SlowLane = MainLoop::lane<2>;
  for (std::uint64_t seed_val = 0; seed_val < 16; ++seed_val) {
    int chaos_res = 0;
    auto hybrid_board = make_board<std::type_identity<Isr50k(int)>>(
        to<MainLoop, 2>() |
        yield() |
        when(to<DspCore1, 2>() | then([](int x) { return x * 3; }) | yield() | then([](int x) { return x + 1; }) | to<MainLoop, 2>(),
             to<SlowLane, 2>() | yield() | then([](int x) { return x + 5; }) | to<MainLoop, 2>()) |
        then([](int a, int b) { return a + b; }) |
        yield() |
        to<Isr50k, 2>() |
        then([&](int v) { chaos_res = v; }));

    [[maybe_unused]] auto [h_entry, h_isr, h_main, h_dsp, h_slow] = hybrid_board.bind_certs<Isr50k, MainLoop, DspCore1, SlowLane>();
    h_entry.admit(9);
    if (!chaos_drive_until_quiescent(hybrid_board, seed_val) || chaos_res != 42) return false;
  }
  return true;
}

constexpr bool test_triple_buffer_and_rw_head_and_yield() {
  using FastLane = MainLoop::lane<1>;
  using SlowLane = MainLoop::lane<2>;

  int sampled_acc = 0;
  auto mixed_board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop, TripleBuffer>() |
      when(to<DspCore1, ShiftRegister>() | then([](int x) { return x * 2; }) | to<MainLoop>(),
           then([](int x) { return x + 3; })) |
      then([&](int a, int b) { sampled_acc += (a + b); }));

  auto [c_isr, c_main, c_dsp] = mixed_board.bind_certs<MainLoop, DspCore1>();
  for (int i = 1; i <= 4; ++i) c_isr.admit(i);
  if (c_main.conduct() != 1 || c_main.conduct() != 0) return false;
  for (int i = 5; i <= 8; ++i) c_isr.admit(i);
  if (c_main.conduct() != 0 || c_dsp.conduct() != 1) return false;
  while (c_main.conduct() + c_dsp.conduct() > 0) {}
  if (sampled_acc != 42) return false;

  std::array<int, 12> micro_trace{};
  std::size_t m_pos = 0;
  int micro_acc = 0;

  auto fast_b = make_board<std::type_identity<Isr50k(int)>>(
      to<FastLane, 8>() | then([&](int x) {
        micro_trace[m_pos++] = 10;
        micro_acc += x;
      }));
  auto slow_b = make_board<std::type_identity<Isr50k(int)>>(
      to<SlowLane, 4>() |
      then([&](int x) {
        micro_trace[m_pos++] = 21;
        return x + 1;
      }) |
      yield() |
      then([&](int x) {
        micro_trace[m_pos++] = 22;
        return x * 2;
      }) |
      yield() |
      then([&](int x) {
        micro_trace[m_pos++] = 23;
        micro_acc += x;
      }));

  auto [f_src, f_c] = fast_b.bind_certs<FastLane>();
  auto [s_src, s_c] = slow_b.bind_certs<SlowLane>();
  auto rw_head = make_rw_head<Quotas<2, 1>>(std::move(f_c), std::move(s_c));

  for (int i = 0; i < 6; ++i) f_src.admit(2);
  s_src.admit(5);
  s_src.admit(8);

  if (rw_head.conduct_until_quiescent() != 12) return false;
  constexpr std::array<int, 12> expected_trace{21, 10, 10, 22, 10, 10, 23, 10, 10, 21, 22, 23};
  return micro_trace == expected_trace && micro_acc == 42;
}

constexpr bool test_same_thread_quota_and_decoupled_roundtrip() {
  using FastLane = MainLoop::lane<1>;
  using SlowLane = MainLoop::lane<2>;
  using Evt = std::variant<int, unsigned>;

  int dummy_out = 0;
  auto gate_board = make_board<std::type_identity<MainLoop(int)>>(
      when(to<FastLane>() | then([](int x) { return x; }) | to<MainLoop>(),
           to<SlowLane>() | then([](int x) { return x; }) | to<MainLoop>(),
           to<Isr50k>() | then([](int x) { return x; }) | to<DspCore1>() | then([](int x) { return x; }) | to<MainLoop>()) |
      then([&](int a, int b, int c) { dummy_out = a + b + c; }));

  auto [g_entry, g_main, g_fast, g_slow, g_isr, g_dsp] = gate_board.bind_certs<MainLoop, FastLane, SlowLane, Isr50k, DspCore1>();
  static_assert(!CanMakeRWHead<Quotas<4, 1>, decltype(g_entry), decltype(g_fast)>);
  static_assert(CanMakeRWHead<Quotas<4, 1>, decltype(g_main), decltype(g_fast)>);
  static_assert(!CanMakeRWHead<Quotas<4, 1>, decltype(g_fast), decltype(g_isr)>);
  static_assert(!CanMakeRWHead<Strides<1, 4>, decltype(g_fast), decltype(g_dsp)>);
  static_assert(CanMakeRWHead<Quotas<4, 1>, decltype(g_fast), decltype(g_slow)>);

  auto run_pipeline = []<typename Arbiter>() {
    std::array<int, 4> pipe_out{};
    std::size_t pipe_pos = 0;

    auto kahn_board = make_board<std::type_identity<Isr50k(int)>>(
        to<FastLane, 4>() |
        then([](int x) { return x * 2; }) |
        to<SlowLane, 1>() |
        then([&](int y) { pipe_out[pipe_pos++] = y + 1; }));

    auto [isr_c, fast_c, slow_c] = kahn_board.template bind_certs<FastLane, SlowLane>();
    auto head = make_rw_head<Arbiter>(std::move(fast_c), std::move(slow_c));

    isr_c.admit(1);
    isr_c.admit(3);
    isr_c.admit(6);
    isr_c.admit(9);

    const std::size_t steps = head.conduct_until_quiescent();
    return std::tuple{steps, pipe_pos, pipe_out};
  };

  auto [steps_q10_1, n1, out_q10_1] = run_pipeline.template operator()<Quotas<10, 1>>();
  auto [steps_s10_1, n2, out_s10_1] = run_pipeline.template operator()<Strides<10, 1>>();
  if (steps_q10_1 != 8 || steps_s10_1 != 8 || n1 != 4 || n2 != 4 || out_q10_1 != out_s10_1) return false;

  int raw_out = 0;
  using RawInDuct = std::type_identity<Isr50k(int)>;
  auto raw_root = materialize(to<FastLane, 2>() | then([&](int x) { raw_out += x * 2; }), EndSink{}, RawInDuct{});
  using RawRoot = decltype(raw_root);

  EntryCert<RawInDuct, RawRoot> raw_entry{std::addressof(raw_root)};
  RWHeadCert<RawRoot, FastLane> raw_head{std::addressof(raw_root)};
  raw_entry.admit(3);
  if (raw_head.conduct() != 1 || raw_out != 6) return false;

  int total = raw_out;
  auto evt_board = make_board<std::type_identity<Isr50k(Evt)>>(
      to<FastLane, 4>() |
      match(then([&](int x) { total += x * 3; }),
            then([&](unsigned u) { total += static_cast<int>(u) + 1; })));
  auto roundtrip_board = make_board<std::type_identity<SlowLane(int)>>(
      to<DspCore1, 2>() | then([](int x) { return x * 2; }) | to<SlowLane, 2>() | then([&](int y) { total += y; }));

  auto [evt_entry, fast_head] = evt_board.bind_certs<FastLane>();
  auto [rt_entry, slow_head, dsp_head] = roundtrip_board.bind_certs<SlowLane, DspCore1>();
  auto coop_head = make_rw_head<Quotas<2, 1>>(std::move(fast_head), std::move(slow_head));

  evt_entry.admit(Evt{5});
  evt_entry.admit(Evt{4u});
  rt_entry.admit(8);

  if (dsp_head.conduct() != 1 || coop_head.conduct_until_quiescent() != 3) return false;
  return total == 42;
}

constexpr bool test_same_core_dual_track_and_epoch_cancellation() {
  using Worker = Domain<{.core = 0, .thread = 0}>;
  using UrgentCmdIsr = Domain<{.core = 0, .thread = 1}>;
  using SensorThread = Domain<{.core = 0, .thread = 2}>;

  using CmdLane = Worker::lane<1>;
  using TelemLane = Worker::lane<2>;
  using PacedRenderLane = Worker::lane<3>;
  using PacedAuditLane = Worker::lane<4>;

  struct EpochStop {};
  struct UrgentGain {
    int delta;
  };
  using CmdMsg = std::variant<EpochStop, UrgentGain>;

  std::uint32_t active_epoch = 1u;
  int latest_sensor = 0;
  int committed_score = 0;
  int aborted_slices = 0;

  auto cmd_board = make_board<std::type_identity<UrgentCmdIsr(CmdMsg)>>(
      to<CmdLane, 4>() |
      match(then([&](EpochStop) { ++active_epoch; }),
            then([&](UrgentGain g) { committed_score += g.delta; })));

  auto telem_board = make_board<std::type_identity<SensorThread(int)>>(
      to<TelemLane, TripleBuffer>() |
      then([&](int snap) { latest_sensor = snap; }));

  struct RenderSlice {
    std::uint32_t epoch;
    int snapshot;
  };

  auto render_board = make_board<std::type_identity<Worker()>>(
      to<PacedRenderLane, 1>() |
      then([&]() {
        committed_score += 2;
        return RenderSlice{active_epoch, latest_sensor};
      }) |
      yield() |
      route([&](const RenderSlice& s) { return (s.epoch == active_epoch) ? 0 : 1; },
            then([&](RenderSlice s) {
              committed_score += s.snapshot;
              return s;
            }) |
                yield() |
                route([&](const RenderSlice& s) { return (s.epoch == active_epoch) ? 0 : 1; },
                      then([&](RenderSlice s) { committed_score += s.snapshot; }),
                      then([&](RenderSlice) { ++aborted_slices; })),
            then([&](RenderSlice) { ++aborted_slices; })));

  auto audit_board = make_board<std::type_identity<Worker()>>(
      to<PacedAuditLane, 1>() |
      then([&]() {
        const int bonus = eval<Worker>(
            when(then([](const int& v) { return (v >= 10) ? 4 : 0; }),
                 then([](const int& v) { return (v % 2 == 0) ? 2 : 0; })) |
                then([](int a, int b) { return a + b; }),
            latest_sensor);
        committed_score += bonus;
      }));

  static_assert(decltype(cmd_board)::register_total_bytes < 64);
  static_assert(decltype(telem_board)::register_total_bytes == 16);
  static_assert(decltype(render_board)::to_node_count == 3);
  static_assert(decltype(audit_board)::to_node_count == 1 && decltype(audit_board)::register_total_bytes <= 2);

  auto [cmd_entry, cmd_head] = cmd_board.bind_certs<CmdLane>();
  auto [telem_entry, telem_head] = telem_board.bind_certs<TelemLane>();
  auto [render_entry, render_head] = render_board.bind_certs<PacedRenderLane>();
  auto [audit_entry, audit_head] = audit_board.bind_certs<PacedAuditLane>();

  auto async_rw_head = make_rw_head<Quotas<4, 1>>(std::move(cmd_head), std::move(telem_head));
  auto paced_rw_head = make_rw_head<Quotas<3, 1>>(std::move(render_head), std::move(audit_head));

  for (int i = 1; i <= 5; ++i) telem_entry.admit(i * 2);
  if (async_rw_head.conduct(4) != 1 || latest_sensor != 10) return false;

  (void)render_entry.try_admit();
  (void)audit_entry.try_admit();
  if (paced_rw_head.conduct(1) != 1 || committed_score != 6) return false;
  if (paced_rw_head.conduct(1) != 1 || committed_score != 8) return false;
  if (paced_rw_head.conduct(1) != 1 || committed_score != 18) return false;

  cmd_entry.admit(CmdMsg{EpochStop{}});
  cmd_entry.admit(CmdMsg{UrgentGain{2}});
  if (async_rw_head.conduct(4) != 2 || active_epoch != 2u || committed_score != 20) return false;

  if (paced_rw_head.conduct(1) != 1 || aborted_slices != 1 || committed_score != 20) return false;

  telem_entry.admit(7);
  cmd_entry.admit(CmdMsg{UrgentGain{6}});
  if (async_rw_head.conduct(4) != 2 || latest_sensor != 7 || committed_score != 26) return false;

  (void)render_entry.try_admit();
  (void)audit_entry.try_admit();
  for (int tick = 0; tick < 4; ++tick) {
    if (paced_rw_head.conduct(1) != 1) return false;
  }

  return committed_score == 42 && aborted_slices == 1 && !paced_rw_head.has_ready() && !async_rw_head.has_ready();
}

using TreeLaneA = MainLoop::lane<11>;
using TreeLaneB = MainLoop::lane<12>;
using TreeLaneC = MainLoop::lane<13>;

constinit int g_tree_static_acc = 0;
constinit auto g_tree_b1 = make_board<std::type_identity<Isr50k(int)>>(to<TreeLaneA, 2>() | then([](int x) { g_tree_static_acc += x; }));
constinit auto g_tree_b2 = make_board<std::type_identity<Isr50k(int)>>(to<TreeLaneB, 2>() | then([](int x) { g_tree_static_acc += x * 2; }));
constinit auto g_tree_b3 = make_board<std::type_identity<Isr50k(int)>>(to<TreeLaneC, 2>() | then([](int x) { g_tree_static_acc += x * 3; }));

constinit const auto g_tree_e1 = g_tree_b1.issue_entry();
constinit const auto g_tree_e2 = g_tree_b2.issue_entry();
constinit const auto g_tree_e3 = g_tree_b3.issue_entry();

constinit auto g_static_nested_rw_head = make_rw_head<Quotas<2, 1>>(
    make_rw_head<Strides<1, 2>>(
        g_tree_b1.issue_rw_head<TreeLaneA>(),
        g_tree_b2.issue_rw_head<TreeLaneB>()),
    g_tree_b3.issue_rw_head<TreeLaneC>());

constexpr bool test_hierarchical_rw_head_tree_composition() {
  using Lane1 = MainLoop::lane<1>;
  using Lane2 = MainLoop::lane<2>;
  using Lane3 = MainLoop::lane<3>;
  using IsrLane1 = Isr50k::lane<1>;
  using IsrLane2 = Isr50k::lane<2>;
  using DspLane1 = DspCore1::lane<1>;
  using DspLane2 = DspCore1::lane<2>;

  std::array<int, 12> t_trace{};
  std::size_t t_pos = 0;
  int t_sum = 0;

  auto b1 = make_board<std::type_identity<Isr50k(int)>>(to<Lane1, 8>() | then([&](int x) {
                                                           t_trace[t_pos++] = 1;
                                                           t_sum += x;
                                                         }));
  auto b2 = make_board<std::type_identity<Isr50k(int)>>(to<Lane2, 8>() | then([&](int x) {
                                                           t_trace[t_pos++] = 2;
                                                           t_sum += x;
                                                         }));
  auto b3 = make_board<std::type_identity<Isr50k(int)>>(to<Lane3, 8>() | then([&](int x) {
                                                           t_trace[t_pos++] = 3;
                                                           t_sum += x;
                                                         }));

  auto isr_b1 = make_board<std::type_identity<MainLoop(int)>>(to<IsrLane1, 2>() | then([](int) {}));
  auto isr_b2 = make_board<std::type_identity<MainLoop(int)>>(to<IsrLane2, 2>() | then([](int) {}));
  auto dsp_b1 = make_board<std::type_identity<MainLoop(int)>>(to<DspLane1, 2>() | then([](int) {}));
  auto dsp_b2 = make_board<std::type_identity<MainLoop(int)>>(to<DspLane2, 2>() | then([](int) {}));

  auto [e1, c1] = b1.bind_certs<Lane1>();
  auto [e2, c2] = b2.bind_certs<Lane2>();
  auto [e3, c3] = b3.bind_certs<Lane3>();

  auto sub_12 = make_rw_head<Strides<1, 1>>(std::move(c1), std::move(c2));
  auto sub_isr = make_rw_head<Quotas<1, 1>>(isr_b1.issue_rw_head<IsrLane1>(), isr_b2.issue_rw_head<IsrLane2>());
  auto sub_dsp = make_rw_head<Quotas<1, 1>>(dsp_b1.issue_rw_head<DspLane1>(), dsp_b2.issue_rw_head<DspLane2>());

  using Sub12T = decltype(sub_12);
  using SubIsrT = decltype(sub_isr);
  using SubDspT = decltype(sub_dsp);
  using C3T = decltype(c3);
  using E1T = decltype(e1);

  static_assert(ValidRWHead<Sub12T> && ValidRWHeadUnit<Sub12T> && !ValidRWHeadCert<Sub12T>);
  static_assert(ValidRWHeadCert<C3T> && ValidRWHeadUnit<C3T> && !ValidRWHead<C3T>);
  static_assert(CanMakeRWHead<Quotas<2, 1>, Sub12T, C3T>);
  static_assert(!CanMakeRWHead<Quotas<2, 1>, Sub12T>);
  static_assert(!CanMakeRWHead<Quotas<2, 1>, Sub12T, E1T>);
  static_assert(!CanMakeRWHead<Quotas<2, 1>, Sub12T, SubIsrT>);
  static_assert(!CanMakeRWHead<Quotas<2, 1>, Sub12T, SubDspT>);

  auto root_head = make_rw_head<Quotas<2, 1>>(std::move(sub_12), std::move(c3));
  if (sub_12.valid() || c3.valid() || !root_head.valid()) return false;

  e1.admit(3);
  e1.admit(3);
  e2.admit(4);
  e2.admit(4);
  e3.admit(5);
  e3.admit(5);
  if (root_head.ready_count() != 3) return false;
  if (root_head.conduct(6) != 6 || root_head.has_ready() || t_sum != 24) return false;
  if (!(t_trace[0] == 3 && t_trace[1] == 1 && t_trace[2] == 2 && t_trace[3] == 3 && t_trace[4] == 1 && t_trace[5] == 2)) {
    return false;
  }

  for (int i = 0; i < 4; ++i) e1.admit(2);
  e3.admit(5);
  e3.admit(5);
  if (root_head.ready_count() != 2) return false;
  if (root_head.conduct_until_quiescent() != 6 || root_head.has_ready()) return false;
  if (!(t_trace[6] == 3 && t_trace[7] == 1 && t_trace[8] == 1 && t_trace[9] == 3 && t_trace[10] == 1 && t_trace[11] == 1)) {
    return false;
  }

  return t_sum == 42;
}

using StaticFastLane = MainLoop::lane<1>;
using StaticSlowLane = MainLoop::lane<2>;
using StaticEvt = std::variant<int, unsigned>;

constinit int g_static_acc = 0;

constinit auto g_static_evt_board = make_board<std::type_identity<Isr50k(StaticEvt)>>(
    to<StaticFastLane, 4>() |
    match(then([](int v) { g_static_acc += v * 2; }),
          then([](unsigned u) { g_static_acc += static_cast<int>(u); })));

constinit auto g_static_self_yield_board = make_board<std::type_identity<StaticSlowLane(int)>>(
    when(then([](const int& x) { return x + 1; }),
         then([](const int& x) { return x + 1; })) |
    yield() |
    then([](int a, int b) { g_static_acc += (a + b); }));

constinit const auto g_static_evt_entry = g_static_evt_board.issue_entry();
constinit const auto g_static_self_entry = g_static_self_yield_board.issue_entry();
constinit auto g_static_coop_head = make_rw_head<Quotas<2, 1>>(
    g_static_evt_board.issue_rw_head<StaticFastLane>(),
    g_static_self_yield_board.issue_rw_head<StaticSlowLane>());

constinit std::atomic<std::uint32_t> g_doorbell_rings{0};
void ring_runtime_bell() noexcept {
  g_doorbell_rings.fetch_add(1u, std::memory_order_release);
}
using BellWorker = Domain<{.core = 0, .thread = 0, .notify = &ring_runtime_bell}>;
using BellSlowLane = BellWorker::lane<1>;

bool test_runtime_constinit_and_single_thread_doorbell_suppression() {
  g_static_acc = 0;
  g_static_evt_entry.admit(StaticEvt{10});
  g_static_evt_entry.admit(StaticEvt{12u});
  g_static_self_entry.admit(4);
  if (g_static_coop_head.conduct_until_quiescent() != 3 || g_static_acc != 42) return false;

  g_tree_static_acc = 0;
  g_tree_e1.admit(6);
  g_tree_e2.admit(9);
  g_tree_e3.admit(6);
  if (g_static_nested_rw_head.conduct_until_quiescent() != 3 || g_tree_static_acc != 42) return false;

  g_doorbell_rings.store(0u, std::memory_order_relaxed);
  int out = 0;
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      to<BellWorker, 2>() |
      then([](int x) { return x + 1; }) |
      to<BellSlowLane, 2>() |
      yield() |
      then([&](int y) { out = y * 2; }));

  auto [entry, fast_c, slow_c] = board.bind_certs<BellWorker, BellSlowLane>();
  entry.admit(20);
  auto head = make_rw_head<Strides<1, 2>>(std::move(fast_c), std::move(slow_c));
  if (head.conduct_until_quiescent() != 3 || out != 42) return false;
  return g_doorbell_rings.load(std::memory_order_acquire) == 1u;
}

static_assert(test_standalone_registers_and_arbiter());
static_assert(test_monochrome_primitives_and_match());
static_assert(test_sese_algebra_and_domain_conservation());
static_assert(test_value_register_boundaries_and_explicit_handles());
static_assert(test_queue_elasticity_and_sese_single_wave_fifo());
static_assert(test_rw_head_certs_budget_and_tail_reentry());
static_assert(test_consteval_multithread_chaos_verification());
static_assert(test_triple_buffer_and_rw_head_and_yield());
static_assert(test_same_thread_quota_and_decoupled_roundtrip());
static_assert(test_same_core_dual_track_and_epoch_cancellation());
static_assert(test_hierarchical_rw_head_tree_composition());

} // namespace

int main() {
  const bool ok =
      test_standalone_registers_and_arbiter() &&
      test_monochrome_primitives_and_match() &&
      test_sese_algebra_and_domain_conservation() &&
      test_value_register_boundaries_and_explicit_handles() &&
      test_queue_elasticity_and_sese_single_wave_fifo() &&
      test_rw_head_certs_budget_and_tail_reentry() &&
      test_triple_buffer_and_rw_head_and_yield() &&
      test_same_thread_quota_and_decoupled_roundtrip() &&
      test_same_core_dual_track_and_epoch_cancellation() &&
      test_hierarchical_rw_head_tree_composition() &&
      test_runtime_constinit_and_single_thread_doorbell_suppression();
  return ok ? 0 : 1;
}
