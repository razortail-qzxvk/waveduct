//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

import std;
import waveduct;

extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept {}

namespace {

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

// 0. Monochrome primitive algebra: associativity, lvalue references, both `match` forms, and `eval`
constexpr bool test_monochrome_primitives_and_match() {
  using Core0 = Domain<{}>;
  static_assert(ValidDomain<Core0> && ValidDomain<Core0::lane<1>>);
  static_assert(std::same_as<Core0, Core0::lane<0>> && !std::same_as<Core0, Core0::lane<1>>);
  static_assert(std::same_as<Core0::lane<1>::lane<2>, Core0::lane<2>>);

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

  int side = 20;
  auto [val, sref] = eval<Core0>(
      when(then([](const int& v) { return v * 2; }),
           then([&](const int& v) -> int& { return side += v; })),
      6);
  sref += val;
  eval<std::type_identity<Core0(int)>>(then([&](int d) { side += d; }), 4);
  if (side != 42) return false;

  auto bad_mut_sel = route([](int& a) { return a = 0; }, then([](int&) {}));
  auto bad_hetero = route([](int v) { return v & 1; }, then([](int v) { return v; }), then([](int v) { return v * 1.5; }));
  static_assert(!CanCouple<decltype(bad_mut_sel), std::type_identity<Core0(int&)>>);
  static_assert(!CanCouple<decltype(bad_hetero), std::type_identity<Core0(int)>>);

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

  static_assert(!CanCouple<decltype(match(selector, then([](ScaleCmd) { return 0; }))), std::type_identity<Core0(int)>>);
  static_assert(!CanCouple<decltype(match([](int v) { return v; }, then([](int v) { return v; }))), std::type_identity<Core0(int)>>);
  static_assert(CanCouple<decltype(direct_match), std::type_identity<Core0(CmdVar)>>);
  static_assert(!CanCouple<decltype(direct_match), std::type_identity<Core0(int)>>);
  if (eval<Core0>(cmd_graph, 10) + eval<Core0>(cmd_graph, -1) != 42) return false;
  if (eval<Core0>(direct_match, CmdVar{ScaleCmd{4, std::make_unique<int>(5)}}) +
          eval<Core0>(direct_match, CmdVar{ErrorCmd{20}}) !=
      42) {
    return false;
  }

  struct MoveOnlyToken {
    MoveOnlyToken(const MoveOnlyToken&) = delete;
    constexpr MoveOnlyToken(MoveOnlyToken&&) noexcept = default;
    int v;
    constexpr explicit MoveOnlyToken(int k) noexcept : v(k) {}
  };
  auto bad_nontrivial_when = when(then([](int v) { return std::make_unique<int>(v); }), then([](int) {}));
  static_assert(!CanCouple<decltype(bad_nontrivial_when), std::type_identity<Core0(int)>>);

  int base = 10;
  int unused = 0;
  int prod = 0;
  eval<Core0>(
      when(then([](const MoveOnlyToken& t) { return t.v * 2; }),
           then([](const MoveOnlyToken&) {}),
           route([](const MoveOnlyToken&) { return 0; },
                 then([&](const MoveOnlyToken&) -> int& { return base += 1; }),
                 then([&](const MoveOnlyToken&) -> int& { return unused; }))) |
          then([&](int scaled, int& ref) {
            prod = scaled * ref;
            ref += 1;
          }),
      MoveOnlyToken{1});
  if (prod != 22 || base != 12) return false;

  auto cut_roundtrip = to<DspCore1>() | then([](int v) { return v; }) | to<Core0>();
  auto cut_yield = yield() | then([](int v) { return v * 2; });
  static_assert(!Evaluable<Core0, decltype(cut_roundtrip), int>);
  static_assert(!Evaluable<Core0, decltype(cut_yield), int>);

  return true;
}

// 1. SESE algebra, strict domain conservation, and zero-overhead Board layout
constexpr bool test_sese_algebra_and_domain_conservation() {
  using Res = std::expected<int, int>;
  auto safe_div = [](int div) {
    return route(
        [div](int x) { return (div != 0 && x % div == 0) ? 0 : 1; },
        then([div](int x) -> Res { return x / div; }),
        then([](int) -> Res { return std::unexpected(-1); }));
  };

  auto mono =
      then([] { return 84; }) |
      to<MainLoop>() |
      when(safe_div(2), safe_div(0)) |
      route(
          [](const Res& a, const Res& b) { return (a.has_value() && b.has_value()) ? 0 : 1; },
          then([](Res a, Res b) { return *a + *b; }),
          then([](Res a, Res b) { return a.value_or(0) + b.error_or(0) + 1; }));

  static_assert(Evaluable<MainLoop, decltype(mono)>);
  static_assert(!Evaluable<MainLoop, decltype(mono), int>);
  static_assert(!Evaluable<std::type_identity<MainLoop(int)>, decltype(mono)>);
  if (eval<MainLoop>(mono) != 42) return false;

  auto div2 = safe_div(2);
  static_assert(Evaluable<MainLoop, decltype(div2), int>);
  if (eval<MainLoop>(div2, 84) != Res{42}) return false;

  static_assert(std::same_as<decltype(make_board<std::type_identity<MainLoop(int)>>(to<MainLoop::lane<0>>() | div2)),
                             decltype(make_board<std::type_identity<MainLoop(int)>>(div2))>);

  auto leaked_when = when(to<DspCore1>() | then([](int x) { return x; }), then([](int x) { return x; }));
  auto leaked_route = route([](int x) { return x & 1; }, then([](int x) { return x; }) | to<DspCore1>(), then([](int x) { return x * 2; }) | to<DspCore1>());
  auto torn_route = route([](int x) { return x & 1; }, to<DspCore1>() | then([](int x) { return x; }), then([](int x) { return x; }));

  static_assert(!CanMakeBoard<std::type_identity<MainLoop(int)>, decltype(leaked_when)>);
  static_assert(!CanMakeBoard<std::type_identity<MainLoop(int)>, decltype(leaked_route)>);
  static_assert(!CanMakeBoard<std::type_identity<MainLoop(int)>, decltype(torn_route)>);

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
  static_assert(FactoredBoard::to_frame_count_for<MainLoop> == 1 && FactoredBoard::to_frame_count_for<Isr50k> == 1 && FactoredBoard::to_frame_count_for<DspCore1> == 1);
  static_assert(FactoredBoard::register_payload_bytes == 3 * (4 * sizeof(int)));
  static_assert(FactoredBoard::register_total_bytes == 20 + 20 + 384);
  static_assert(FactoredBoard::register_overhead_bytes == 4 + 4 + 368);

  auto [f_entry, f_isr, f_main, f_dsp] = factored_route_board.bind_certs<Isr50k, MainLoop, DspCore1>();
  f_entry.admit(10);
  if (f_dsp.conduct() != 1 || routed_sum != 30) return false;

  f_entry.admit(3);
  if (f_main.conduct() != 1) return false;
  if (f_isr.conduct() != 1) return false;
  if (f_dsp.conduct() != 1 || routed_sum != 42) return false;

  auto roundtrip = then([] { return 21; }) | to<DspCore1>() | then([](int x) { return x * 2; }) | to<MainLoop>();
  static_assert(CanMakeBoard<std::type_identity<MainLoop()>, decltype(roundtrip)>);
  static_assert(!Evaluable<MainLoop, decltype(roundtrip)>);

  int fast_acc = 0;
  int slow_acc = 0;
  auto lane_board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop>() |
      then([&](int x) {
        fast_acc += x;
        return x * 10;
      }) |
      to<SlowMainLane>() |
      then([&](int y) { slow_acc += y; }));

  using LaneBoard = decltype(lane_board);
  static_assert(LaneBoard::domain_count == 3 && LaneBoard::rw_head_domain_count == 2 && LaneBoard::to_node_count == 2);
  static_assert(LaneBoard::register_total_bytes == 20 + 20 && LaneBoard::register_overhead_bytes == 4 + 4);

  auto [cert_isr, cert_fast, cert_slow] = lane_board.bind_certs<MainLoop, SlowMainLane>();
  cert_isr.admit(1);
  cert_isr.admit(3);
  if (cert_fast.conduct_until_quiescent() != 2) return false;
  if (fast_acc != 4 || slow_acc != 0) return false;
  if (cert_slow.conduct(1) != 1 || slow_acc != 10) return false;
  if (cert_slow.conduct(1) != 1 || slow_acc != 40) return false;

  return true;
}

// 2. Pure-value register boundaries and explicit workspace-pointer ping-pong
constexpr bool test_value_register_boundaries_and_explicit_handles() {
  struct MoveOnlyToken {
    int v;
    constexpr explicit MoveOnlyToken(int x) noexcept : v(x) {}
    MoveOnlyToken(const MoveOnlyToken&) = delete;
    constexpr MoveOnlyToken(MoveOnlyToken&&) noexcept = default;
  };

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
  auto bad_when_move = when(to<DspCore1>() | then([](MoveOnlyToken t) { return t.v; }) | to<MainLoop>(),
                            then([](const MoveOnlyToken& t) { return t.v; }));

  static_assert(!CanMakeBoard<std::type_identity<Isr50k(std::unique_ptr<int>)>, decltype(bad_heap_to)>);
  static_assert(!CanMakeBoard<std::type_identity<Isr50k(std::array<int, 50>)>, decltype(bad_big_to)>);
  static_assert(!CanMakeBoard<std::type_identity<Isr50k(int&)>, decltype(bad_mut_ref_to)>);
  static_assert(!CanMakeBoard<std::type_identity<MainLoop(MoveOnlyToken)>, decltype(bad_when_move)>);

  int moved_out = 0;
  auto linear_move_board = make_board<std::type_identity<Isr50k(MoveOnlyToken)>>(
      to<DspCore1>() |
      then([](MoveOnlyToken tok) { return MoveOnlyToken{tok.v * 2}; }) |
      to<Isr50k>() |
      then([&](MoveOnlyToken tok) { moved_out = tok.v; }));

  auto [m_entry, m_isr, m_dsp] = linear_move_board.bind_certs<Isr50k, DspCore1>();
  m_entry.admit(MoveOnlyToken{21});
  if (m_dsp.conduct() != 1) return false;
  if (m_isr.conduct() != 1 || moved_out != 42) return false;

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
  if (p_main.conduct(1) != 1) return false;
  if (p_dsp.conduct(1) != 1) return false;
  if (p_main.conduct(1) != 1) return false;
  if (p_dsp.conduct(1) != 1) return false;
  if (p_isr.conduct(2) != 2) return false;

  return completed_sum == 42 && buf_a.result == 18 && buf_b.result == 24;
}

// 3. 4-slot SPSC queue elasticity and 1-byte async SESE single-wave FIFO envelope
constexpr bool test_queue_elasticity_and_sese_single_wave_fifo() {
  int when_acc = 0;
  auto burst_when_board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop>() |
      when(to<DspCore1>() | then([](int x) { return x * 2; }) | to<MainLoop>(),
           then([](int x) { return x + 1; })) |
      then([&](int a, int b) { when_acc += (a + b); }));

  auto [b_isr, b_main, b_dsp] = burst_when_board.bind_certs<MainLoop, DspCore1>();
  for (int i = 1; i <= 4; ++i) {
    if (!b_isr.try_admit(i)) return false;
  }
  if (b_isr.try_admit(99)) return false;

  if (b_main.conduct() != 1) return false;
  if (b_main.conduct() != 0) return false;

  while (b_dsp.conduct() + b_main.conduct() > 0) {}
  if (when_acc != 34) return false;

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

  if (f_main.conduct() != 1) return false;
  if (f_dsp1.conduct() != 1) return false;
  if (f_main.conduct() != 0) return false;

  if (f_dsp2.conduct() != 1) return false;
  if (f_main.conduct() != 2) return false;
  if (f_isr.conduct(2) != 2) return false;

  return out_pos == 2 && fifo_out[0] == 30 && fifo_out[1] == 12 && (fifo_out[0] + fifo_out[1] == 42);
}

// 4. Orthogonal `EntryCert` / `RWHeadCert` bijection, budgeted `conduct(budget)`, and tail reentry
constexpr bool test_rw_head_certs_budget_and_tail_reentry() {
  int acc = 0;
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop>() |
      then([](int x) { return x + 3; }) |
      to<DspCore1>() |
      then([&](int y) { acc += y * 2; }));

  using BoardT = decltype(board);
  static_assert(sizeof(BoardT) == BoardT::root_bytes);
  static_assert(!CanBindCerts<BoardT>);
  static_assert(!CanBindCerts<BoardT, MainLoop>);
  static_assert(!CanBindCerts<BoardT, Isr50k, MainLoop, DspCore1>);
  static_assert(!CanBindCerts<BoardT, MainLoop, MainLoop>);
  static_assert(!CanBindCerts<BoardT, MainLoop, UnusedDomain>);
  static_assert(CanBindCerts<BoardT, MainLoop, DspCore1>);

  auto cut_free_board = make_board<std::type_identity<MainLoop(int)>>(then([](int) {}));
  using CutFreeBoard = decltype(cut_free_board);
  static_assert(CutFreeBoard::rw_head_domain_count == 0 && CanBindCerts<CutFreeBoard> && !CanBindCerts<CutFreeBoard, MainLoop>);
  [[maybe_unused]] auto [cut_free_entry] = cut_free_board.bind_certs<>();

  auto [c_isr, c_main_raw, c_dsp] = board.bind_certs<MainLoop, DspCore1>();
  auto c_main = std::move(c_main_raw);
  if (c_main_raw.valid() || !c_main.valid()) return false;

  using IsrCert = decltype(c_isr);
  using MainCert = decltype(c_main);
  using DspCert = decltype(c_dsp);

  static_assert(!std::is_copy_constructible_v<IsrCert> && std::is_move_constructible_v<IsrCert>);
  static_assert(CertCanAdmit<IsrCert, int> && !CertCanConduct<IsrCert>);
  static_assert(!CertCanAdmit<MainCert, int> && CertCanConduct<MainCert>);
  static_assert(!CertCanAdmit<DspCert, int> && CertCanConduct<DspCert>);
  static_assert(!RefExposesRawFrame<decltype(c_main.to_frame_refs().template at<0>())>);

  c_isr.admit(1);
  c_isr.admit(4);
  c_isr.admit(7);

  if (c_main.conduct(2) != 2) return false;
  if (c_dsp.conduct(1) != 1 || acc != 8) return false;
  if (c_main.conduct_until_quiescent() != 1) return false;
  if (c_dsp.conduct_until_quiescent() != 2 || acc != 42) return false;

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

// 5. Super-dimension `consteval` multithreaded chaos model checking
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
  using Trace = std::array<int, 4>;

  auto run_with_seed = [](std::uint64_t seed) {
    Trace trace{};
    std::size_t pos = 0;
    int result = 0;

    auto board = make_board<std::type_identity<Isr50k(int)>>(
        to<MainLoop, 2>() |
        when(to<DspCore1>() |
                 then([&](int x) {
                   trace[pos++] = 11;
                   return x * 2;
                 }) |
                 to<MainLoop>() |
                 then([&](int x) {
                   trace[pos++] = 12;
                   return x + 1;
                 }),
             to<DspCore2>() |
                 then([&](int x) {
                   trace[pos++] = 21;
                   return x * 2;
                 }) |
                 to<MainLoop>() |
                 then([&](int x) {
                   trace[pos++] = 22;
                   return x + 1;
                 })) |
        route([](int a, int b) { return (a + b == 42) ? 0 : 1; },
              then([](int a, int b) { return a + b; }),
              then([](int, int) { return -1; })) |
        to<Isr50k>() |
        then([&](int v) { result = v; }));

    [[maybe_unused]] auto [c_entry, c_isr, c_main, c_dsp1, c_dsp2] = board.bind_certs<Isr50k, MainLoop, DspCore1, DspCore2>();
    c_entry.admit(10);
    if (!chaos_drive_until_quiescent(board, seed)) result = -1;
    return std::tuple{result, trace};
  };

  bool saw_core1_first = false;
  bool saw_core2_first = false;

  for (std::uint64_t s = 0; s < 24; ++s) {
    auto [r1, t1] = run_with_seed(s);
    auto [r2, t2] = run_with_seed(s);
    if (r1 != 42 || t1 != t2) return false;

    std::size_t p11 = 0, p12 = 0, p21 = 0, p22 = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      if (t1[i] == 11) p11 = i;
      if (t1[i] == 12) p12 = i;
      if (t1[i] == 21) p21 = i;
      if (t1[i] == 22) p22 = i;
    }
    if (!(p11 < p12 && p21 < p22)) return false;

    if (p11 < p21) saw_core1_first = true;
    if (p21 < p11) saw_core2_first = true;
  }

  return saw_core1_first && saw_core2_first;
}

// 6. `TripleBuffer` wait-free backpressure breaker & tear-free snapshot sampling
constexpr bool test_triple_buffer_to_strategy_and_backpressure_breaker() {
  static_assert(CanSelect3ArgTo<MainLoop, TripleBuffer>);
  static_assert(!CanSelect3ArgTo<MainLoop, Bogus3Reg>);
  static_assert(CanSelectCapTo<MainLoop, 1> && !CanSelectCapTo<MainLoop, 0>);

  auto mono_tb = then([](int x) { return x * 2; }) | to<MainLoop, TripleBuffer>();
  static_assert(Evaluable<MainLoop, decltype(mono_tb), int>);
  if (eval<MainLoop>(mono_tb, 21) != 42) return false;

  int sampled_acc = 0;
  auto mixed_board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop, TripleBuffer>() |
      when(to<DspCore1, ShiftRegister>() | then([](int x) { return x * 2; }) | to<MainLoop>(),
           then([](int x) { return x + 3; })) |
      then([&](int a, int b) { sampled_acc += (a + b); }));

  using MixedBoard = decltype(mixed_board);
  static_assert(MixedBoard::to_node_count == 3);
  static_assert(MixedBoard::register_payload_bytes == 12 + 16 + 16);
  static_assert(MixedBoard::register_total_bytes == 16 + 384 + 384);

  auto [c_isr, c_main, c_dsp] = mixed_board.bind_certs<MainLoop, DspCore1>();

  for (int i = 1; i <= 4; ++i) {
    if (!c_isr.can_admit()) return false;
    c_isr.admit(i);
  }
  if (c_main.conduct() != 1) return false;
  if (c_main.conduct() != 0) return false;

  for (int i = 5; i <= 8; ++i) {
    if (!c_isr.can_admit()) return false;
    c_isr.admit(i);
  }
  if (c_main.conduct() != 0) return false;

  if (c_dsp.conduct() != 1) return false;
  while (c_main.conduct() + c_dsp.conduct() > 0) {}
  return sampled_acc == 42;
}

consteval bool test_triple_buffer_snapshot_consteval_chaos() {
  struct SensorFrame {
    int seq;
    int checksum;
  };
  for (std::uint64_t seed = 0; seed < 16; ++seed) {
    SplitMix64 rng{seed};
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
    if (!chaos_drive_until_quiescent(frame_board, seed) || torn || last_seq != 42) return false;
  }
  return true;
}

// 7. Same-thread `RWHead` collaboration under `Quotas` and `Strides` (including round-trip boards)
constexpr bool test_same_thread_rw_head_quota_collaboration() {
  using FastLane = MainLoop::lane<1>;
  using SlowLane = MainLoop::lane<2>;

  int dummy_out = 0;
  auto gate_board = make_board<std::type_identity<MainLoop(int)>>(
      when(to<FastLane>() | then([](int x) { return x; }) | to<MainLoop>(),
           to<SlowLane>() | then([](int x) { return x; }) | to<MainLoop>(),
           to<Isr50k>() | then([](int x) { return x; }) | to<DspCore1>() | then([](int x) { return x; }) | to<MainLoop>()) |
      then([&](int a, int b, int c) { dummy_out = a + b + c; }));

  auto [g_entry, g_main, g_fast, g_slow, g_isr, g_dsp] = gate_board.bind_certs<MainLoop, FastLane, SlowLane, Isr50k, DspCore1>();
  using EntryC = decltype(g_entry);
  using MainC = decltype(g_main);
  using FastC = decltype(g_fast);
  using SlowC = decltype(g_slow);
  using IsrC = decltype(g_isr);
  using DspC = decltype(g_dsp);

  static_assert(CertCanAdmit<EntryC, int> && !CertCanConduct<EntryC>);
  static_assert(!CertCanAdmit<MainC, int> && CertCanConduct<MainC>);
  static_assert(!ValidQuotasSpec<4> && !ValidQuotasSpec<4, 0> && ValidQuotasSpec<4, 1>);
  static_assert(!ValidStridesSpec<1> && !ValidStridesSpec<1, 0> && ValidStridesSpec<1, 4>);
  static_assert(!CanMakeRWHead<int, FastC, SlowC>);
  static_assert(!CanMakeRWHead<Quotas<4, 1>, EntryC, FastC>);
  static_assert(CanMakeRWHead<Quotas<4, 1>, MainC, FastC>);
  static_assert(!CanMakeRWHead<Quotas<4, 1>, FastC, IsrC>);
  static_assert(!CanMakeRWHead<Strides<1, 4>, FastC, DspC>);
  static_assert(!CanMakeRWHead<Quotas<4, 2, 1>, FastC, SlowC>);
  static_assert(CanMakeRWHead<Quotas<4, 1>, FastC, SlowC>);
  static_assert(CanMakeRWHead<Strides<1, 4>, FastC, SlowC>);

  std::array<int, 10> order_trace{};
  std::size_t trace_pos = 0;
  int fast_sum = 0;
  int slow_sum = 0;

  auto fast_pipe = make_board<std::type_identity<MainLoop(int)>>(
      to<FastLane, 8>() | then([&](int x) {
        order_trace[trace_pos++] = 1;
        fast_sum += x;
      }));
  auto slow_pipe = make_board<std::type_identity<MainLoop(int)>>(
      to<SlowLane, 8>() | then([&](int x) {
        order_trace[trace_pos++] = 2;
        slow_sum += x;
      }));

  auto [src_fast, c_fast] = fast_pipe.bind_certs<FastLane>();
  auto [src_slow, c_slow] = slow_pipe.bind_certs<SlowLane>();

  auto head_4_1 = make_rw_head<Quotas<4, 1>>(std::move(c_fast), std::move(c_slow));
  using Head41 = decltype(head_4_1);
  static_assert(!CertCanAdmit<Head41, int>);
  static_assert(Head41::strides == std::array<std::size_t, 2>{1, 4});
  if (c_fast.valid() || c_slow.valid() || !head_4_1.valid()) return false;

  for (int i = 0; i < 8; ++i) src_fast.admit(3);
  src_slow.admit(9);
  src_slow.admit(9);
  if (trace_pos != 0 || head_4_1.ready_count() != 2) return false;

  if (head_4_1.conduct(5) != 5) return false;
  if (!(order_trace[0] == 2 && order_trace[1] == 1 && order_trace[2] == 1 && order_trace[3] == 1 && order_trace[4] == 1)) {
    return false;
  }
  if (head_4_1.conduct_until_quiescent() != 5) return false;
  if (!(order_trace[5] == 2 && order_trace[6] == 1 && order_trace[7] == 1 && order_trace[8] == 1 && order_trace[9] == 1)) {
    return false;
  }
  if (head_4_1.has_ready() || (fast_sum + slow_sum) != 42) return false;

  auto run_pipeline = []<typename Arbiter>() {
    std::array<int, 4> out{};
    std::size_t pos = 0;

    auto kahn_board = make_board<std::type_identity<Isr50k(int)>>(
        to<FastLane, 4>() |
        then([](int x) { return x * 2; }) |
        to<SlowLane, 1>() |
        then([&](int y) { out[pos++] = y + 1; }));

    auto [isr_c, fast_c, slow_c] = kahn_board.template bind_certs<FastLane, SlowLane>();
    auto head = make_rw_head<Arbiter>(std::move(fast_c), std::move(slow_c));

    isr_c.admit(1);
    isr_c.admit(3);
    isr_c.admit(6);
    isr_c.admit(9);

    const std::size_t steps = head.conduct_until_quiescent();
    return std::tuple{steps, pos, out};
  };

  auto [steps_q10_1, n1, out_q10_1] = run_pipeline.template operator()<Quotas<10, 1>>();
  auto [steps_s10_1, n2, out_s10_1] = run_pipeline.template operator()<Strides<10, 1>>();
  auto [steps_q3_2, n3, out_q3_2] = run_pipeline.template operator()<Quotas<3, 2>>();

  if (steps_q10_1 != 8 || steps_s10_1 != 8 || steps_q3_2 != 8) return false;
  if (n1 != 4 || n2 != 4 || n3 != 4 || out_q10_1 != out_s10_1 || out_q10_1 != out_q3_2) return false;

  int kahn_sum = 0;
  for (int v : out_q3_2) kahn_sum += v;
  return kahn_sum == 42;
}

// 8. Intra-domain `yield()` micro-stepping and hybrid cut chaos
constexpr bool test_yield_micro_stepping() {
  using FastLane = MainLoop::lane<1>;
  using SlowLane = MainLoop::lane<2>;

  int single_out = 0;
  std::array<int, 4> single_steps{};
  std::size_t s_pos = 0;

  auto single_domain_yield_board = make_board<std::type_identity<MainLoop(int)>>(
      then([&](int x) {
        single_steps[s_pos++] = 1;
        return x + 2;
      }) |
      yield() |
      when(yield() | then([&](int x) {
             single_steps[s_pos++] = 2;
             return x * 2;
           }),
           then([&](const int& x) {
             single_steps[s_pos++] = 3;
             return x + 6;
           })) |
      route([](int a, int b) { return (a == b) ? 0 : 1; },
            yield() | then([&](int a, int b) {
              single_steps[s_pos++] = 4;
              return a + b + 10;
            }),
            then([](int, int) { return -1; })) |
      then([&](int v) { single_out = v; }));

  using SingleYBoard = decltype(single_domain_yield_board);
  static_assert(SingleYBoard::domain_count == 1 && SingleYBoard::rw_head_domain_count == 1 && SingleYBoard::to_node_count == 3);

  auto [s_entry, s_cert] = single_domain_yield_board.bind_certs<MainLoop>();
  static_assert(CertCanAdmit<decltype(s_entry), int> && !CertCanConduct<decltype(s_entry)>);
  static_assert(!CertCanAdmit<decltype(s_cert), int> && CertCanConduct<decltype(s_cert)>);

  s_entry.admit(6);
  if (s_pos != 1 || single_steps[0] != 1 || s_entry.can_admit() || single_out != 0) return false;
  if (s_cert.conduct(1) != 1 || s_pos != 2 || single_steps[1] != 3 || single_out != 0) return false;
  if (s_cert.conduct_until_quiescent() == 0 || single_out != -1) return false;

  s_pos = 0;
  single_out = 0;
  s_entry.admit(4);
  if (s_pos != 1 || single_out != 0) return false;
  if (s_cert.conduct(1) != 1 || s_pos != 2 || single_out != 0) return false;
  if (s_cert.conduct(1) != 1 || s_pos != 3 || single_out != 0) return false;
  if (s_cert.conduct(1) != 1 || s_pos != 4 || single_out != 34) return false;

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

consteval bool test_hybrid_cut_consteval_chaos() {
  using SlowLane = MainLoop::lane<2>;
  for (std::uint64_t seed = 0; seed < 16; ++seed) {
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
    if (!chaos_drive_until_quiescent(hybrid_board, seed) || chaos_res != 42) return false;
  }
  return true;
}

// 9. `constinit` static residency, decoupled `issue_entry`/`issue_rw_head`, and chained `match`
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

template <typename B, typename D>
concept CanIssueRWHead = requires(B& b) { b.template issue_rw_head<D>(); };

static_assert(CanIssueRWHead<decltype(g_static_evt_board), StaticFastLane>);
static_assert(!CanIssueRWHead<decltype(g_static_evt_board), Isr50k>);
static_assert(!CanIssueRWHead<decltype(g_static_evt_board), UnusedDomain>);

constinit const auto g_static_evt_entry = g_static_evt_board.issue_entry();
constinit const auto g_static_self_entry = g_static_self_yield_board.issue_entry();
constinit auto g_static_coop_head = make_rw_head<Quotas<2, 1>>(
    g_static_evt_board.issue_rw_head<StaticFastLane>(),
    g_static_self_yield_board.issue_rw_head<StaticSlowLane>());

constexpr bool test_decoupled_certs_roundtrip_and_chained_match() {
  using FastLane = MainLoop::lane<1>;
  using SlowLane = MainLoop::lane<2>;
  using Evt = std::variant<int, unsigned>;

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
      to<DspCore1, 2>() |
      then([](int x) { return x * 2; }) |
      to<SlowLane, 2>() |
      then([&](int y) { total += y; }));

  auto [evt_entry, fast_head] = evt_board.bind_certs<FastLane>();
  auto [rt_entry, slow_head, dsp_head] = roundtrip_board.bind_certs<SlowLane, DspCore1>();
  auto coop_head = make_rw_head<Quotas<2, 1>>(std::move(fast_head), std::move(slow_head));

  evt_entry.admit(Evt{5});
  evt_entry.admit(Evt{4u});
  rt_entry.admit(8);

  if (dsp_head.conduct() != 1) return false;
  if (coop_head.conduct_until_quiescent() != 3) return false;
  return total == 42;
}

// 9b. Same-core (`same_core`) + non-evaporating self-fed lanes (`Worker -> Worker::lane<K>`, `single_thread`)
//     dual-track `RWHead` pacing (`conduct(budget)` + `conduct(1)`) and forward `epoch` O(1) cancellation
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

// 9c. Hierarchical `RWHead` tree composition (nested sub-`RWHead`s, mixed `Quotas`/`Strides`, HFQ group inheritance)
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

// 10. Runtime cross-thread doorbell + `single_thread` zero-self-ring verification + `constinit` board execution
constinit std::atomic<std::uint32_t> runtime_dsp_doorbell{0};
constinit std::atomic<std::uint32_t> runtime_main_doorbell{0};
void wake_runtime_dsp() noexcept {
  runtime_dsp_doorbell.fetch_add(1, std::memory_order_release);
  runtime_dsp_doorbell.notify_one();
}
void wake_runtime_main() noexcept {
  runtime_main_doorbell.fetch_add(1, std::memory_order_release);
}

using RtMain = Domain<{.core = 0, .thread = 0, .notify = &wake_runtime_main}>;
using RtSlowLane = RtMain::lane<1>;
using RtIsr = Domain<{.core = 0, .thread = 1}>;
using RtDsp = Domain<{.core = 1, .notify = &wake_runtime_dsp}>;

bool test_runtime_multithread_and_constinit_boards() {
  // (a) Verify `constinit` static boards & certificates execute cleanly at runtime
  g_static_acc = 0;
  g_static_evt_entry.admit(StaticEvt{10});  // 20
  g_static_evt_entry.admit(StaticEvt{12u}); // 12
  g_static_self_entry.admit(4);             // (4+1) + (4+1) = 10 -> 42
  if (g_static_coop_head.conduct_until_quiescent() != 3 || g_static_acc != 42) return false;

  g_tree_static_acc = 0;
  g_tree_e1.admit(6);
  g_tree_e2.admit(9);
  g_tree_e3.admit(6);
  if (g_static_nested_rw_head.conduct_until_quiescent() != 3 || g_tree_static_acc != 42) return false;

  // (b) Verify `single_thread` intra-thread `to<RtSlowLane>()` and `yield()` emit 0 spurious doorbell rings
  runtime_main_doorbell.store(0, std::memory_order_relaxed);
  int lane_out = 0;
  auto intra_board = make_board<std::type_identity<RtIsr(int)>>(
      to<RtMain, 2>() |
      then([](int x) { return x + 1; }) |
      to<RtSlowLane, 2>() |
      yield() |
      then([&](int y) { lane_out = y * 2; }));
  auto [i_entry, i_fast, i_slow] = intra_board.bind_certs<RtMain, RtSlowLane>();
  i_entry.admit(20); // 1 cross-thread ring (RtIsr -> RtMain)
  auto intra_head = make_rw_head<Strides<1, 2>>(std::move(i_fast), std::move(i_slow));
  if (intra_head.conduct_until_quiescent() != 3 || lane_out != 42) return false;
  if (runtime_main_doorbell.load(std::memory_order_acquire) != 1u) return false;

  // (c) Multi-thread cross-core roundtrip with `std::jthread` worker
  int out = 0;
  auto board = make_board<std::type_identity<RtIsr(int)>>(
      then([](int raw) { return raw + 1; }) |
      to<RtDsp, 2>() |
      then([](int x) { return x * 2; }) |
      to<RtMain>() |
      when(to<RtDsp>() | then([](int y) { return y + 4; }) | to<RtMain>(),
           then([](int y) { return y + 1; })) |
      route([](int a, int b) { return (a > b) ? 0 : 1; },
            then([](int a, int b) { return a + b; }),
            then([](int, int) { return 0; })) |
      to<RtIsr>() |
      then([&](int applied) { out += applied; }));

  auto [isr_entry, isr_cert, main_cert, dsp_cert] = board.bind_certs<RtIsr, RtMain, RtDsp>();

  std::atomic<bool> stop_dsp{false};
  std::jthread dsp_worker([cert = std::move(dsp_cert), &stop_dsp]() {
    while (true) {
      const std::uint32_t seen = runtime_dsp_doorbell.load(std::memory_order_acquire);
      if (cert.conduct_until_quiescent() > 0) continue;
      if (stop_dsp.load(std::memory_order_acquire) && !cert.has_ready()) break;
      runtime_dsp_doorbell.wait(seen, std::memory_order_acquire);
    }
  });

  isr_entry.admit(1);
  isr_entry.admit(5);

  std::size_t completed = 0;
  while (completed < 2) {
    main_cert.conduct();
    completed += isr_cert.conduct();
    std::this_thread::yield();
  }

  stop_dsp.store(true, std::memory_order_release);
  wake_runtime_dsp();
  dsp_worker.join();
  return out == 42;
}

static_assert(test_monochrome_primitives_and_match());
static_assert(test_sese_algebra_and_domain_conservation());
static_assert(test_value_register_boundaries_and_explicit_handles());
static_assert(test_queue_elasticity_and_sese_single_wave_fifo());
static_assert(test_rw_head_certs_budget_and_tail_reentry());
static_assert(test_consteval_multithread_chaos_verification());
static_assert(test_triple_buffer_to_strategy_and_backpressure_breaker());
static_assert(test_triple_buffer_snapshot_consteval_chaos());
static_assert(test_same_thread_rw_head_quota_collaboration());
static_assert(test_yield_micro_stepping());
static_assert(test_hybrid_cut_consteval_chaos());
static_assert(test_decoupled_certs_roundtrip_and_chained_match());
static_assert(test_same_core_dual_track_and_epoch_cancellation());
static_assert(test_hierarchical_rw_head_tree_composition());

} // namespace

int main() {
  const bool ok =
      test_monochrome_primitives_and_match() &&
      test_sese_algebra_and_domain_conservation() &&
      test_value_register_boundaries_and_explicit_handles() &&
      test_queue_elasticity_and_sese_single_wave_fifo() &&
      test_rw_head_certs_budget_and_tail_reentry() &&
      test_triple_buffer_to_strategy_and_backpressure_breaker() &&
      test_same_thread_rw_head_quota_collaboration() &&
      test_yield_micro_stepping() &&
      test_decoupled_certs_roundtrip_and_chained_match() &&
      test_same_core_dual_track_and_epoch_cancellation() &&
      test_hierarchical_rw_head_tree_composition() &&
      test_runtime_multithread_and_constinit_boards();

  return ok ? 0 : 1;
}
