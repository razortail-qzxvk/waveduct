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

template <typename PreprocessInDuct, typename Graph>
concept CanMakeBoard = requires(Graph g) {
  make_board<PreprocessInDuct>(g);
};

template <typename DOrInDuct, typename Graph, typename... Args>
concept CanEval = requires(Graph g, Args&&... args) {
  eval<DOrInDuct>(g, std::forward<Args>(args)...);
};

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

template <typename QuotaSeq, typename... Certs>
concept CanMakeRWHeadSeq = []<std::size_t... Qs>(std::index_sequence<Qs...>) {
  return requires(Certs... cs) {
    make_rw_head<Qs...>(std::move(cs)...);
  };
}(QuotaSeq{});

// 0. Monochrome primitive algebra: type-level associativity, lvalue references, `match`, and `eval`
constexpr bool test_monochrome_primitives_and_match() {
  using Core0 = Domain<{}>;
  static_assert(ValidDomain<Core0> && ValidDomain<Core0::lane<1>>);
  static_assert(std::same_as<Core0, Core0::lane<0>> && !std::same_as<Core0, Core0::lane<1>>);
  static_assert(std::same_as<Core0::lane<1>::lane<2>, Core0::lane<2>>);

  // (a) Left-associated AST normalization: `(a | b) | c` and `a | (b | c)` have identical types
  auto s1 = then([](int x) { return x * 2; });
  auto s2 = then([](int x) { return x + 1; });
  auto s3 = then([](int x) { return x + 2; });
  static_assert(std::same_as<decltype((s1 | s2) | s3), decltype(s1 | (s2 | s3))>);
  static_assert(!CanCouple<decltype(s1 | s2 | s3), std::type_identity<Core0()>>);
  static_assert(CanCouple<decltype(s1 | s2 | s3), std::type_identity<Core0(int)>>);

  // (b) Lvalue reference passthrough (`int& -> int& -> void`) and multi-return `eval`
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

  // (c) `route` read-only selector & homogeneity gatekeeping + `std::variant` `match` with move-only payloads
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

  static_assert(!CanCouple<decltype(match(selector, then([](ScaleCmd) { return 0; }))), std::type_identity<Core0(int)>>);
  static_assert(!CanCouple<decltype(match([](int v) { return v; }, then([](int v) { return v; }))), std::type_identity<Core0(int)>>);
  if (eval<Core0>(cmd_graph, 10) + eval<Core0>(cmd_graph, -1) != 42) return false;

  // (d) Monochrome `when` with move-only input borrow, `void` unit elimination, and `int&` output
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

  // (e) `eval` statically rejects cross-domain roundtrips and intra-domain `yield` cuts
  auto cut_roundtrip = to<DspCore1>() | then([](int v) { return v; }) | to<Core0>();
  auto cut_yield = yield() | then([](int v) { return v * 2; });
  static_assert(!CanEval<Core0, decltype(cut_roundtrip), int>);
  static_assert(!CanEval<Core0, decltype(cut_yield), int>);

  return true;
}

// 1. SESE algebra and strict domain conservation (`then` / `route` / `when` conserve domain; only `to` crosses)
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

  static_assert(CanEval<MainLoop, decltype(mono)>);
  static_assert(!CanEval<MainLoop, decltype(mono), int>);
  static_assert(!CanEval<std::type_identity<MainLoop(int)>, decltype(mono)>);
  if (eval<MainLoop>(mono) != 42) return false;

  auto div2 = safe_div(2);
  static_assert(CanEval<MainLoop, decltype(div2), int>);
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
  static_assert(FactoredBoard::to_node_count == 3);
  static_assert(FactoredBoard::to_frame_count_for<MainLoop> == 1 && FactoredBoard::to_frame_count_for<Isr50k> == 1 && FactoredBoard::to_frame_count_for<DspCore1> == 1);
  static_assert(FactoredBoard::register_payload_bytes == 3 * (4 * sizeof(int)));
  static_assert(FactoredBoard::register_total_bytes == 20 + 20 + 384);
  static_assert(FactoredBoard::register_overhead_bytes == 4 + 4 + 368);

  auto [f_isr, f_main, f_dsp] = factored_route_board.bind_certs<Isr50k, MainLoop, DspCore1>();
  f_isr.admit(10);
  if (f_dsp.conduct() != 1 || routed_sum != 30) return false;

  f_isr.admit(3);
  if (f_main.conduct() != 1) return false;
  if (f_isr.conduct() != 1) return false;
  if (f_dsp.conduct() != 1 || routed_sum != 42) return false;

  auto roundtrip = then([] { return 21; }) | to<DspCore1>() | then([](int x) { return x * 2; }) | to<MainLoop>();
  static_assert(CanMakeBoard<std::type_identity<MainLoop()>, decltype(roundtrip)>);
  static_assert(!CanEval<MainLoop, decltype(roundtrip)>);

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
  static_assert(LaneBoard::domain_count == 3 && LaneBoard::to_node_count == 2);
  static_assert(LaneBoard::register_total_bytes == 20 + 20 && LaneBoard::register_overhead_bytes == 4 + 4);

  auto [cert_isr, cert_fast, cert_slow] = lane_board.bind_certs<Isr50k, MainLoop, SlowMainLane>();
  cert_isr.admit(1);
  cert_isr.admit(3);
  if (cert_fast.conduct_until_quiescent() != 2) return false;
  if (fast_acc != 4 || slow_acc != 0) return false;
  if (cert_slow.conduct(1) != 1 || slow_acc != 10) return false;
  if (cert_slow.conduct(1) != 1 || slow_acc != 40) return false;

  return true;
}

// 2. Value-only register boundaries and explicit workspace pointer ping-pong pipelines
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

  auto [m_isr, m_dsp] = linear_move_board.bind_certs<Isr50k, DspCore1>();
  m_isr.admit(MoveOnlyToken{21});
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

  auto [p_isr, p_main, p_dsp] = pingpong_board.bind_certs<Isr50k, MainLoop, DspCore1>();
  p_isr.admit(&buf_a);
  p_isr.admit(&buf_b);
  if (p_main.conduct(1) != 1) return false;
  if (p_dsp.conduct(1) != 1) return false;
  if (p_main.conduct(1) != 1) return false;
  if (p_dsp.conduct(1) != 1) return false;
  if (p_isr.conduct(2) != 2) return false;

  return completed_sum == 42 && buf_a.result == 18 && buf_b.result == 24;
}

// 3. Default 4-stage `ShiftRegister` elasticity and 1-byte async SESE single-wave causal FIFO lock
constexpr bool test_queue_elasticity_and_sese_single_wave_fifo() {
  int when_acc = 0;
  auto burst_when_board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop>() |
      when(to<DspCore1>() | then([](int x) { return x * 2; }) | to<MainLoop>(),
           then([](int x) { return x + 1; })) |
      then([&](int a, int b) { when_acc += (a + b); }));

  auto [b_isr, b_main, b_dsp] = burst_when_board.bind_certs<Isr50k, MainLoop, DspCore1>();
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

  auto [f_isr, f_main, f_dsp1, f_dsp2] = strict_fifo_route.bind_certs<Isr50k, MainLoop, DspCore1, DspCore2>();
  f_isr.admit(10);
  f_isr.admit(6);

  if (f_main.conduct() != 1) return false;
  if (f_dsp1.conduct() != 1) return false;
  if (f_main.conduct() != 0) return false;

  if (f_dsp2.conduct() != 1) return false;
  if (f_main.conduct() != 2) return false;
  if (f_isr.conduct(2) != 2) return false;

  return out_pos == 2 && fifo_out[0] == 30 && fifo_out[1] == 12 && (fifo_out[0] + fifo_out[1] == 42);
}

// 4. Bijective `RWHeadCert` minting, budgeted `conduct(budget)`, and tail-reentrant `admit`
constexpr bool test_rw_head_certs_budget_and_tail_reentry() {
  int acc = 0;
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop>() |
      then([](int x) { return x + 3; }) |
      to<DspCore1>() |
      then([&](int y) { acc += y * 2; }));

  using BoardT = decltype(board);
  static_assert(!CanBindCerts<BoardT>);
  static_assert(!CanBindCerts<BoardT, Isr50k, MainLoop>);
  static_assert(!CanBindCerts<BoardT, Isr50k, MainLoop, MainLoop>);
  static_assert(!CanBindCerts<BoardT, Isr50k, MainLoop, UnusedDomain>);
  static_assert(CanBindCerts<BoardT, Isr50k, MainLoop, DspCore1>);

  auto [c_isr, c_main_raw, c_dsp] = board.bind_certs<Isr50k, MainLoop, DspCore1>();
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
  void (*reinject)(void*, int) = nullptr;
  void* cert_ptr = nullptr;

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
          reinject(cert_ptr, 7);
        }
      }));

  auto [r_main, r_dsp] = reentry_board.bind_certs<MainLoop, DspCore1>();
  using ReentryMainCert = decltype(r_main);
  cert_ptr = static_cast<void*>(std::addressof(r_main));
  reinject = [](void* ptr, int v) {
    static_cast<ReentryMainCert*>(ptr)->admit(v);
  };

  r_main.admit(7);
  while (r_dsp.conduct() + r_main.conduct() > 0) {}

  return tail_acc == 42 && round == 2;
}

// 5. `consteval` multithreaded chaos model checking over global `ToFrame` cuts (`all_to_frame_refs`)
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
    bool matched = false;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      matched = ((Is == pick ? (fired = sigma.template at<Is>().conduct(), true) : false) || ...);
    }(std::make_index_sequence<M>{});
    if (!matched || !fired) return false;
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

    [[maybe_unused]] auto [c_isr, c_main, c_dsp1, c_dsp2] = board.bind_certs<Isr50k, MainLoop, DspCore1, DspCore2>();
    c_isr.admit(10);
    const bool ok = chaos_drive_until_quiescent(board, seed);
    return std::tuple{ok ? result : -1, trace};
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

// 6. Dual `to` register strategies (`ShiftRegister` vs. `TripleBuffer` backpressure breaker)
constexpr bool test_triple_buffer_to_strategy_and_backpressure_breaker() {
  static_assert(CanSelect3ArgTo<MainLoop, TripleBuffer>);
  static_assert(!CanSelect3ArgTo<MainLoop, Bogus3Reg>);
  static_assert(CanSelectCapTo<MainLoop, 1> && !CanSelectCapTo<MainLoop, 0>);
  static_assert(std::same_as<decltype(to<DspCore1>()), decltype(to<DspCore1, ShiftRegister>())>);

  auto mono_tb = then([](int x) { return x * 2; }) | to<MainLoop, TripleBuffer>();
  static_assert(CanEval<MainLoop, decltype(mono_tb), int>);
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

  auto [c_isr, c_main, c_dsp] = mixed_board.bind_certs<Isr50k, MainLoop, DspCore1>();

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
  if (sampled_acc != 42) return false;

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

    auto [f_isr, f_dsp, f_main] = frame_board.bind_certs<Isr50k, DspCore1, MainLoop>();
    for (int step = 1; step <= 21; ++step) {
      f_isr.admit(SensorFrame{step * 2, step * 20});
      if ((rng.next() & 1ULL) != 0ULL) f_dsp.conduct();
      if ((rng.next() & 1ULL) != 0ULL) f_main.conduct();
    }
    while (f_dsp.conduct() + f_main.conduct() > 0) {}
    if (torn || last_seq != 42) return false;
  }

  return true;
}

// 7. Same-thread multi-lane quota collaboration (`RWHead` / `make_rw_head`)
constexpr bool test_same_thread_rw_head_quota_collaboration() {
  using FastLane = MainLoop::lane<1>;
  using SlowLane = MainLoop::lane<2>;

  int dummy_out = 0;
  auto gate_board = make_board<std::type_identity<MainLoop(int)>>(
      when(to<FastLane>() | then([](int x) { return x; }) | to<MainLoop>(),
           to<SlowLane>() | then([](int x) { return x; }) | to<MainLoop>(),
           to<Isr50k>() | then([](int x) { return x; }) | to<DspCore1>() | then([](int x) { return x; }) | to<MainLoop>()) |
      then([&](int a, int b, int c) { dummy_out = a + b + c; }));

  auto [g_entry, g_fast, g_slow, g_isr, g_dsp] = gate_board.bind_certs<MainLoop, FastLane, SlowLane, Isr50k, DspCore1>();
  using EntryC = decltype(g_entry);
  using FastC = decltype(g_fast);
  using SlowC = decltype(g_slow);
  using IsrC = decltype(g_isr);
  using DspC = decltype(g_dsp);

  static_assert(EntryC::is_entry_domain && EntryC::has_to_frames);
  static_assert(!CanMakeRWHeadSeq<std::index_sequence<4, 1>, EntryC, FastC>);
  static_assert(!CanMakeRWHeadSeq<std::index_sequence<4, 1>, FastC, IsrC>);
  static_assert(!CanMakeRWHeadSeq<std::index_sequence<4, 1>, FastC, DspC>);
  static_assert(!CanMakeRWHeadSeq<std::index_sequence<4>, FastC>);
  static_assert(!CanMakeRWHeadSeq<std::index_sequence<4, 0>, FastC, SlowC>);
  static_assert(!CanMakeRWHeadSeq<std::index_sequence<4, 2, 1>, FastC, SlowC>);
  static_assert(CanMakeRWHeadSeq<std::index_sequence<4, 1>, FastC, SlowC>);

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

  auto [src_fast, c_fast] = fast_pipe.bind_certs<MainLoop, FastLane>();
  auto [src_slow, c_slow] = slow_pipe.bind_certs<MainLoop, SlowLane>();

  auto head_4_1 = make_rw_head<4, 1>(std::move(c_fast), std::move(c_slow));
  using Head41 = decltype(head_4_1);
  static_assert(!CertCanAdmit<Head41, int>);
  static_assert(Head41::strides == std::array<std::size_t, 2>{1, 4});
  if (c_fast.valid() || c_slow.valid() || !head_4_1.valid()) return false;

  for (int i = 0; i < 8; ++i) {
    src_fast.admit(3);
  }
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

  auto run_pipeline_with_quota = []<std::size_t QFast, std::size_t QSlow>() {
    std::array<int, 4> out{};
    std::size_t pos = 0;

    auto kahn_board = make_board<std::type_identity<Isr50k(int)>>(
        to<FastLane, 4>() |
        then([](int x) { return x * 2; }) |
        to<SlowLane, 1>() |
        then([&](int y) { out[pos++] = y + 1; }));

    auto [isr_c, fast_c, slow_c] = kahn_board.template bind_certs<Isr50k, FastLane, SlowLane>();
    auto head = make_rw_head<QFast, QSlow>(std::move(fast_c), std::move(slow_c));

    isr_c.admit(1);
    isr_c.admit(3);
    isr_c.admit(6);
    isr_c.admit(9);

    const std::size_t steps = head.conduct_until_quiescent();
    return std::tuple{steps, pos, out};
  };

  auto [steps_10_1, n1, out_10_1] = run_pipeline_with_quota.template operator()<10, 1>();
  auto [steps_1_10, n2, out_1_10] = run_pipeline_with_quota.template operator()<1, 10>();
  auto [steps_3_2, n3, out_3_2] = run_pipeline_with_quota.template operator()<3, 2>();

  if (steps_10_1 != 8 || steps_1_10 != 8 || steps_3_2 != 8) return false;
  if (n1 != 4 || n2 != 4 || n3 != 4 || out_10_1 != out_1_10 || out_10_1 != out_3_2) return false;

  int kahn_sum = 0;
  for (int v : out_3_2) kahn_sum += v;
  return kahn_sum == 42;
}

// 8. `yield()` intra-domain micro-stepping and reverse-topological draining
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
  static_assert(SingleYBoard::domain_count == 1 && SingleYBoard::to_node_count == 3);

  auto [s_cert] = single_domain_yield_board.bind_certs<MainLoop>();
  static_assert(CertCanAdmit<decltype(s_cert), int> && CertCanConduct<decltype(s_cert)>);

  s_cert.admit(6);
  if (s_pos != 1 || single_steps[0] != 1 || s_cert.can_admit() || single_out != 0) return false;

  if (s_cert.conduct(1) != 1) return false;
  if (s_pos != 2 || single_steps[1] != 3 || single_out != 0) return false;
  if (s_cert.conduct_until_quiescent() == 0 || single_out != -1) return false;

  s_pos = 0;
  single_out = 0;
  s_cert.admit(4);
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

  auto [f_src, f_c] = fast_b.bind_certs<Isr50k, FastLane>();
  auto [s_src, s_c] = slow_b.bind_certs<Isr50k, SlowLane>();
  auto rw_head = make_rw_head<2, 1>(std::move(f_c), std::move(s_c));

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

    [[maybe_unused]] auto [h_isr, h_main, h_dsp, h_slow] = hybrid_board.bind_certs<Isr50k, MainLoop, DspCore1, SlowLane>();
    h_isr.admit(9);
    if (!chaos_drive_until_quiescent(hybrid_board, seed) || chaos_res != 42) return false;
  }
  return true;
}

// 9. Runtime cross-thread `std::atomic_ref` + `DomainDesc::notify` doorbell execution
constinit std::atomic<std::uint32_t> runtime_dsp_doorbell{0};
void wake_runtime_dsp() noexcept {
  runtime_dsp_doorbell.fetch_add(1, std::memory_order_release);
  runtime_dsp_doorbell.notify_one();
}

using RtMain = Domain<{.core = 0, .thread = 0}>;
using RtIsr = Domain<{.core = 0, .thread = 1}>;
using RtDsp = Domain<{.core = 1, .notify = &wake_runtime_dsp}>;

bool test_runtime_multithread_doorbell() {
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

  auto [isr_cert, main_cert, dsp_cert] = board.bind_certs<RtIsr, RtMain, RtDsp>();

  std::atomic<bool> stop_dsp{false};
  std::jthread dsp_worker([cert = std::move(dsp_cert), &stop_dsp]() {
    while (true) {
      const std::uint32_t seen = runtime_dsp_doorbell.load(std::memory_order_acquire);
      if (cert.conduct_until_quiescent() > 0) continue;
      if (stop_dsp.load(std::memory_order_acquire) && !cert.has_ready()) break;
      runtime_dsp_doorbell.wait(seen, std::memory_order_acquire);
    }
  });

  isr_cert.admit(1);
  isr_cert.admit(5);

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

// Compile-time formal proofs (`consteval` evaluation)
static_assert(test_monochrome_primitives_and_match());
static_assert(test_sese_algebra_and_domain_conservation());
static_assert(test_value_register_boundaries_and_explicit_handles());
static_assert(test_queue_elasticity_and_sese_single_wave_fifo());
static_assert(test_rw_head_certs_budget_and_tail_reentry());
static_assert(test_consteval_multithread_chaos_verification());
static_assert(test_triple_buffer_to_strategy_and_backpressure_breaker());
static_assert(test_same_thread_rw_head_quota_collaboration());
static_assert(test_yield_micro_stepping());
static_assert(test_hybrid_cut_consteval_chaos());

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
      test_runtime_multithread_doorbell();

  return ok ? 0 : 1;
}
