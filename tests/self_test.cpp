//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

import std;
import waveduct;

namespace {

using namespace waveduct;

// 1. Linear pipeline and open-subgraph associativity: a | (b | c) == (a | b) | c
constexpr bool test_linear_and_associativity() {
  auto sub = then([](int x) { return x * 2; }) | then([](int y) { return y + 2; });
  return eval(admit(20) | sub) == 42;
}

// 2. Multi-source confluence: when(admit(10) | ..., admit(22) | ...) | then(+)
constexpr bool test_multi_source_when() {
  auto work = when(admit(10) | then([](int x) { return x * 2; }),
                   admit(22) | then([](int y) { return y + 0; })) |
              then([](int a, int b) { return a + b; });
  return eval(std::move(work)) == 42;
}

// 3. Native 1-to-N-to-1 diamond DAG without explicit split (including void unit elimination)
constexpr bool test_diamond_when() {
  int side_effect = 0;
  auto work = admit(10) |
              when(then([](int x) { return x * 3; }),
                   then([&](int x) { side_effect += x; }),
                   then([](int x) { return x + 2; })) |
              then([](int a, int b) { return a + b; });
  int res = eval(std::move(work));
  return res == 42 && side_effect == 10;
}

// 4. Nested diamond + back-to-back chained `when`: 0 moves (`when_frame` is non-movable)
constexpr bool test_nested_and_chained_when() {
  auto work = admit(5) |
              when(when(then([](int x) { return x * 2; }),
                        then([](int x) { return x * 3; })),
                   then([](int x) { return x + 2; })) |
              then([](int a, int b, int c) { return a + b + c; }) | // 10 + 15 + 7 = 32
              when(then([](int s) { return s + 5; }),
                   then([](int s) { return s - 27; })) |
              then([](int u, int v) { return u + v; }); // 37 + 5 = 42
  return eval(std::move(work)) == 42;
}

// 5. Move-only payload across a diamond `when` (zero `shared_ptr`, zero heap ref-counting)
constexpr bool test_move_only_diamond() {
  auto work = admit(std::make_unique<int>(10)) |
              when(then([](const std::unique_ptr<int>& p) { return std::make_unique<int>(*p * 2); }),
                   then([](const std::unique_ptr<int>& p) { return *p + 12; })) |
              then([](std::unique_ptr<int> a, int b) { return *a + b; });
  return eval(std::move(work)) == 42;
}

// 6. `route` exclusive dispatch + move-only ownership passthrough
constexpr bool test_route_move_only_passthrough() {
  auto make_pipeline = [](int init_val) {
    return admit(std::make_unique<int>(init_val)) |
           route(
               [](const std::unique_ptr<int>& p) { return *p >= 20 ? 1 : 0; },
               then([](std::unique_ptr<int> p) { return *p + 32; }),
               then([](std::unique_ptr<int> p) { return *p * 2; }));
  };
  return eval(make_pipeline(10)) == 42 && eval(make_pipeline(21)) == 42;
}

// 7. Bidirectional `when` <-> `route` nesting + SESE head conservation with `std::expected`
constexpr bool test_when_route_interleaved() {
  using res_t = std::expected<int, int>;
  auto safe_branch = [](int divisor) {
    return route(
        [divisor](int x) { return (divisor != 0 && x % divisor == 0) ? 0 : 1; },
        then([divisor](int x) -> res_t { return x / divisor; }),
        then([](int) -> res_t { return std::unexpected(-1); }));
  };

  auto work = admit(84) |
              when(safe_branch(2),   // branch 0 -> expected(42)
                   safe_branch(0)) | // branch 1 -> unexpected(-1)
              route(
                  [](const res_t& a, const res_t& b) { return (a.has_value() && b.has_value()) ? 0 : 1; },
                  when(then([](const res_t& a, const res_t& b) { return *a + *b; }),
                       then([](const res_t&, const res_t&) { return 0; })) |
                      then([](int x, int y) { return x + y; }),
                  then([](res_t a, res_t b) { return a.value_or(0) + b.error_or(0) + 1; }));

  return eval(std::move(work)) == 42;
}

// 8. Compile-time rejection of heterogeneous `route` exits; valid once unified via `std::variant`
template <typename G>
concept has_valid_sig = requires(const G& g) { transfer_sig(g, sig<void()>{}); };

constexpr bool test_route_homogeneity_constraint() {
  auto bad_hetero = admit(1) | route([](int x) { return x; },
                                     then([](int x) { return x; }),
                                     then([](int x) { return x * 1.5; }));

  using var_t = std::variant<int, double>;
  auto good_variant = admit(1) | route([](int x) { return x; },
                                       then([](int x) -> var_t { return x; }),
                                       then([](int x) -> var_t { return x * 1.5; }));

  const var_t out = eval(std::move(good_variant));
  const auto* p_val = std::get_if<double>(&out);
  return !has_valid_sig<decltype(bad_hetero)> &&
         has_valid_sig<decltype(good_variant)> &&
         (p_val != nullptr && *p_val == 1.5);
}

// 9. Compile-time wavefront capacity theorem: `when` sums (+), `route` takes maximum (max)
consteval bool test_compile_time_max_frontier() {
  auto g = admit(1) |
           route([](int x) { return x; },
                 when(yield() | then([](int x) { return x; }),
                      when(yield() | then([](int x) { return x; }),
                           yield() | then([](int x) { return x; }))) |
                     then([](int a, int b, int c) { return a + b + c; }), // width = 1 + (1 + 1) = 3
                 when(yield() | then([](int x) { return x; }),
                      yield() | then([](int x) { return x; })) |
                     then([](int a, int b) { return a + b; }));           // width = 1 + 1 = 2
  return max_frontier_v<decltype(g)> == 3;
}

// 10. `frontier` + `yield` interleaving: hostless evaporation, phase-locked stepping, and seed determinism
constexpr bool test_frontier_interleaving_and_seed_determinism() {
  using trace_t = std::array<int, 4>;

  auto run_trace = [](auto runner) {
    trace_t trace{};
    std::size_t pos = 0;
    auto make_graph = [&] {
      return admit(10) |
             when(yield() | then([&](int x) { trace[pos++] = 11; return x * 2; }) |
                      yield() | then([&](int x) { trace[pos++] = 12; return x + 1; }),
                  yield() | then([&](int x) { trace[pos++] = 21; return x * 2; }) |
                      yield() | then([&](int x) { trace[pos++] = 22; return x + 1; })) |
             then([](int a, int b) { return a + b; });
    };
    int res = runner(make_graph());
    return std::pair{res, trace};
  };

  // (a) Direct `eval` without frontier: `yield` evaporates at compile time -> DFS [11, 12, 21, 22]
  auto [r_direct, t_direct] = run_trace([](auto g) { return eval(std::move(g)); });
  if (r_direct != 42 || t_direct != trace_t{11, 12, 21, 22}) return false;

  // (b) Explicit `step_phase`: lock-step equal-phase advancement [11, 21] -> [12, 22]
  {
    trace_t phase_trace{};
    std::size_t pos = 0;
    int out = 0;
    auto g = admit(10) |
             when(yield() | then([&](int x) { phase_trace[pos++] = 11; return x * 2; }) |
                      yield() | then([&](int x) { phase_trace[pos++] = 12; return x + 1; }),
                  yield() | then([&](int x) { phase_trace[pos++] = 21; return x * 2; }) |
                      yield() | then([&](int x) { phase_trace[pos++] = 22; return x + 1; })) |
             then([](int a, int b) { return a + b; });
    frontier_for<decltype(g)> f{};
    auto board = materialize(std::move(g), commit([&](int v) { out = v; }), &f);
    push(board);
    if (step_phase(f) != 2 || pos != 2) return false;
    if (step_phase(f) != 2 || !f.empty() || out != 42) return false;
    if (phase_trace != trace_t{11, 21, 12, 22}) return false;
  }

  // (c) LIFO policy: [21, 22, 11, 12]
  auto [r_lifo, t_lifo] = run_trace([](auto g) { return eval(std::move(g), lifo_policy{}); });
  if (r_lifo != 42 || t_lifo != trace_t{21, 22, 11, 12}) return false;

  // (d) Seeded chaos interleaving: causal partial-order preservation and 100% bit-exact replay
  bool saw_ab_ba = false;
  bool saw_ba_ab = false;
  for (std::uint64_t s = 0; s < 16; ++s) {
    auto [r1, t1] = run_trace([s](auto g) { return eval(std::move(g), seed_policy{s}); });
    auto [r2, t2] = run_trace([s](auto g) { return eval(std::move(g), seed_policy{s}); });
    if (r1 != 42 || t1 != t2) return false;

    std::size_t p11 = 0, p12 = 0, p21 = 0, p22 = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      if (t1[i] == 11) p11 = i;
      if (t1[i] == 12) p12 = i;
      if (t1[i] == 21) p21 = i;
      if (t1[i] == 22) p22 = i;
    }
    if (!(p11 < p12 && p21 < p22)) return false;

    if (t1 == trace_t{11, 21, 22, 12}) saw_ab_ba = true;
    if (t1 == trace_t{21, 11, 12, 22}) saw_ba_ab = true;
  }
  return saw_ab_ba && saw_ba_ab;
}

// 11. Reusable resident open-circuit board + soft real-time `step_n` budget + move-only across `yield`
constexpr bool test_reusable_board_and_move_only_yield() {
  auto open_circuit =
      when(yield() | then([](int x) { return x * 2; }),
           yield() | then([](int x) { return x + 2; })) |
      then([](int a, int b) { return a + b; });

  frontier_for<decltype(open_circuit)> f{};
  int committed = 0;
  auto board = materialize(std::move(open_circuit),
                           commit([&](int v) { committed = v; }),
                           sig<void(int)>{},
                           &f);

  int sum_ticks = 0;
  for (int input : {3, 4, 5}) {
    push(board, input + 0);
    while (!f.empty()) {
      step_n(f, 1, fifo_policy{});
    }
    sum_ticks += committed;
  }
  if (sum_ticks != 42) return false;

  auto move_work =
      admit(std::make_unique<int>(10)) |
      when(yield() | then([](const std::unique_ptr<int>& p) { return std::make_unique<int>(*p * 2); }) | yield(),
           yield() | then([](const std::unique_ptr<int>& p) { return *p + 12; }) | yield()) |
      yield() |
      then([](std::unique_ptr<int> a, int b) { return *a + b; });

  return eval(std::move(move_work), seed_policy{2026}) == 42;
}

// 12. Immediate `when_frame` slot reset across waves + tail-reentrant `push` inside `commit`
constexpr bool test_when_slot_reset_and_tail_reentry() {
  struct tracked_box {
    int* active_payloads;
    int* raw_shells;
    int val;

    constexpr tracked_box(int* payloads, int* shells, int v) noexcept
        : active_payloads(payloads), raw_shells(shells), val(v) {
      ++(*active_payloads);
      ++(*raw_shells);
    }
    tracked_box(const tracked_box&) = delete;
    tracked_box& operator=(const tracked_box&) = delete;
    constexpr tracked_box(tracked_box&& other) noexcept
        : active_payloads(std::exchange(other.active_payloads, nullptr)),
          raw_shells(other.raw_shells),
          val(other.val) {
      ++(*raw_shells);
    }
    tracked_box& operator=(tracked_box&&) = delete;
    constexpr ~tracked_box() {
      if (active_payloads != nullptr) --(*active_payloads);
      --(*raw_shells);
    }
  };

  // (a) Zero idle retention between waves: `fork_ctx` and `join_slots` destruct prior to `commit`
  {
    int payloads = 0;
    int shells = 0;
    int sum = 0;
    bool clean_at_commit = true;

    auto circuit =
        when(yield() | then([&](const tracked_box& in) { return tracked_box{&payloads, &shells, in.val * 2}; }),
             yield() | then([&](const tracked_box& in) { return tracked_box{&payloads, &shells, in.val + 2}; }));

    frontier_for<decltype(circuit)> f{};
    auto board = materialize(
        std::move(circuit),
        commit([&](tracked_box&& a, tracked_box&& b) {
          if (payloads != 2 || shells != 3) clean_at_commit = false;
          sum += a.val + b.val;
        }),
        sig<void(tracked_box)>{},
        &f);

    for (int sample : {3, 4, 5}) {
      push(board, tracked_box{&payloads, &shells, sample});
      drain(f, fifo_policy{});
      if (payloads != 0 || shells != 0) return false;
    }
    if (!clean_at_commit || sum != 42) return false;
  }

  // (b) Tail-reentrant `push(board, ...)` inside `commit` prior to reading current wave outputs
  {
    int payloads = 0;
    int shells = 0;
    int total = 0;
    std::array<int, 3> inputs{3, 4, 5};
    std::size_t next_idx = 0;

    void (*kick_next)(void*, int*, int*, int) = nullptr;
    void* board_addr = nullptr;

    auto circuit =
        when(then([&](const tracked_box& in) { return tracked_box{&payloads, &shells, in.val * 2}; }),
             then([&](const tracked_box& in) { return tracked_box{&payloads, &shells, in.val + 2}; }));

    auto board = materialize(
        std::move(circuit),
        commit([&](tracked_box&& a, tracked_box&& b) {
          if (next_idx < inputs.size()) {
            const int next_val = inputs[next_idx++];
            kick_next(board_addr, &payloads, &shells, next_val);
          }
          total += a.val + b.val;
        }),
        sig<void(tracked_box)>{},
        unbound{});

    using board_t = decltype(board);
    board_addr = static_cast<void*>(std::addressof(board));
    kick_next = [](void* ptr, int* p_cnt, int* s_cnt, int v) {
      push(*static_cast<board_t*>(ptr), tracked_box{p_cnt, s_cnt, v});
    };

    const int first_val = inputs[next_idx++];
    kick_next(board_addr, &payloads, &shells, first_val);

    if (total != 42 || payloads != 0 || shells != 0) return false;
  }

  return true;
}

// Compile-time formal proofs (`consteval` evaluation)
static_assert(test_linear_and_associativity());
static_assert(test_multi_source_when());
static_assert(test_diamond_when());
static_assert(test_nested_and_chained_when());
static_assert(test_move_only_diamond());
static_assert(test_route_move_only_passthrough());
static_assert(test_when_route_interleaved());
static_assert(test_route_homogeneity_constraint());
static_assert(test_compile_time_max_frontier());
static_assert(test_frontier_interleaving_and_seed_determinism());
static_assert(test_reusable_board_and_move_only_yield());
static_assert(test_when_slot_reset_and_tail_reentry());

} // namespace

int main() {
  // Execute runtime counterparts as well so ASan/UBSan and `-fno-exceptions` builds verify codegen.
  const bool ok =
      test_linear_and_associativity() &&
      test_multi_source_when() &&
      test_diamond_when() &&
      test_nested_and_chained_when() &&
      test_move_only_diamond() &&
      test_route_move_only_passthrough() &&
      test_when_route_interleaved() &&
      test_route_homogeneity_constraint() &&
      test_frontier_interleaving_and_seed_determinism() &&
      test_reusable_board_and_move_only_yield() &&
      test_when_slot_reset_and_tail_reentry();

  return ok ? 0 : 1;
}
