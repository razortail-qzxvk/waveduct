//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:endpoints;
import std;
import :core;
import :frontier;

// clang-format off

export namespace waveduct {

// ============================================================================
// 1. Left Boundary Node (Host -> Dataflow Admission): `admit`
// - One-shot move admission source; reusable multi-wave boards should leave the
//   entry open (`unbound`) and feed payloads per wave via `push(board, args...)`.
// ============================================================================

template <typename Tuple, typename Pred = unbound, typename Succ = unbound>
struct admit_node {
  [[no_unique_address]] Tuple values;
  [[no_unique_address]] Pred pred{};
  [[no_unique_address]] Succ succ{};
};

template <typename T>
constexpr bool is_unbound_admit_v = false;
template <typename Tuple, typename Pred>
constexpr bool is_unbound_admit_v<admit_node<Tuple, Pred, unbound>> = true;

template <typename... Ts>
constexpr auto admit(Ts&&... vals) {
  using tuple_t = std::tuple<std::decay_t<Ts>...>;
  return admit_node<tuple_t>{tuple_t{std::forward<Ts>(vals)...}};
}

template <typename PredArg, typename Curr>
  requires is_unbound_admit_v<std::remove_cvref_t<Curr>>
constexpr auto chain(PredArg&& pred, Curr&& curr) {
  using tuple_t = decltype(curr.values);
  using old_pred_t = decltype(curr.pred);
  if constexpr (std::same_as<old_pred_t, unbound>) {
    using new_pred_t = std::remove_cvref_t<PredArg>;
    return admit_node<tuple_t, new_pred_t, unbound>{
        std::forward_like<Curr>(curr.values),
        std::forward<PredArg>(pred),
        unbound{}};
  } else {
    auto next_pred = chain(std::forward<PredArg>(pred), std::forward_like<Curr>(curr.pred));
    return admit_node<tuple_t, decltype(next_pred), unbound>{
        std::forward_like<Curr>(curr.values),
        std::move(next_pred),
        unbound{}};
  }
}

template <typename Curr, typename SuccArg, typename InSig, typename Ctx>
  requires is_unbound_admit_v<std::remove_cvref_t<Curr>>
constexpr auto materialize(Curr&& curr, SuccArg&& succ, InSig in_sig, Ctx ctx) {
  using tuple_t = decltype(curr.values);
  using old_pred_t = decltype(curr.pred);
  using bound_t = admit_node<tuple_t, unbound, std::remove_cvref_t<SuccArg>>;
  if constexpr (std::same_as<old_pred_t, unbound>) {
    return bound_t{std::forward_like<Curr>(curr.values), unbound{}, std::forward<SuccArg>(succ)};
  } else {
    return materialize(
        std::forward_like<Curr>(curr.pred),
        bound_t{std::forward_like<Curr>(curr.values), unbound{}, std::forward<SuccArg>(succ)},
        in_sig,
        ctx);
  }
}

template <typename... Ts, typename Pred, typename Succ, typename InSig>
constexpr auto transfer_sig(const admit_node<std::tuple<Ts...>, Pred, Succ>&, InSig) {
  return sig<void(Ts...)>{};
}

template <typename Tuple, typename Pred, typename Succ>
consteval auto max_frontier(const admit_node<Tuple, Pred, Succ>&) {
  return size_tag<max_frontier_v<Pred>>{};
}

template <typename Tuple, typename Pred, typename Succ, typename... Ignored>
  requires(!std::same_as<Succ, unbound>)
constexpr void push(admit_node<Tuple, Pred, Succ>& curr, Ignored&&...) {
  std::apply([&](auto&... vals) { push(curr.succ, std::move(vals)...); }, curr.values);
}

// ============================================================================
// 2. Right Boundary Node (Dataflow -> Host Sink): `commit`
// - Terminates `push` traversal and delivers final outputs to the host callback.
// ============================================================================

template <typename Fn>
struct commit_node {
  [[no_unique_address]] Fn fn;
};

template <typename Fn>
constexpr auto commit(Fn&& fn) {
  return commit_node<std::decay_t<Fn>>{std::forward<Fn>(fn)};
}

template <typename Fn, typename... Args>
constexpr void push(commit_node<Fn>& curr, Args&&... args) {
  curr.fn(std::forward<Args>(args)...);
}

// ============================================================================
// 3. Synchronous / Compile-Time Closed-Loop Evaluators: `eval`
// ============================================================================

template <typename Sig>
struct eval_runner;

template <>
struct eval_runner<void()> {
  template <typename Graph>
  static constexpr void run(Graph&& graph) {
    auto root = materialize(std::forward<Graph>(graph), commit([] {}));
    push(root);
  }
  template <typename Graph, typename Policy>
  static constexpr void run_on(Graph&& graph, Policy&& policy) {
    frontier_for<Graph> f{};
    auto root = materialize(std::forward<Graph>(graph), commit([] {}), &f);
    push(root);
    drain(f, std::forward<Policy>(policy));
  }
};

template <typename T>
struct eval_runner<void(T)> {
  template <typename Graph>
  static constexpr T run(Graph&& graph) {
    std::optional<typename slot_arg_box<T>::stored_t> res{};
    auto root = materialize(std::forward<Graph>(graph),
                            commit([&](auto&& v) { res.emplace(slot_arg_box<T>::pack(std::forward<decltype(v)>(v))); }));
    push(root);
    return slot_arg_box<T>::unpack(*res);
  }
  template <typename Graph, typename Policy>
  static constexpr T run_on(Graph&& graph, Policy&& policy) {
    std::optional<typename slot_arg_box<T>::stored_t> res{};
    frontier_for<Graph> f{};
    auto root = materialize(std::forward<Graph>(graph),
                            commit([&](auto&& v) { res.emplace(slot_arg_box<T>::pack(std::forward<decltype(v)>(v))); }),
                            &f);
    push(root);
    drain(f, std::forward<Policy>(policy));
    return slot_arg_box<T>::unpack(*res);
  }
};

template <typename T0, typename T1, typename... Ts>
struct eval_runner<void(T0, T1, Ts...)> {
  using packed_t = std::tuple<typename slot_arg_box<T0>::stored_t,
                              typename slot_arg_box<T1>::stored_t,
                              typename slot_arg_box<Ts>::stored_t...>;

  static constexpr std::tuple<T0, T1, Ts...> unpack_all(packed_t& p) {
    return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      return std::tuple<T0, T1, Ts...>(
          slot_arg_box<T0>::unpack(std::get<0>(p)),
          slot_arg_box<T1>::unpack(std::get<1>(p)),
          slot_arg_box<Ts>::unpack(std::get<Is + 2>(p))...);
    }(std::index_sequence_for<Ts...>{});
  }

  template <typename Graph>
  static constexpr std::tuple<T0, T1, Ts...> run(Graph&& graph) {
    std::optional<packed_t> res{};
    auto root = materialize(std::forward<Graph>(graph),
                            commit([&](auto&& v0, auto&& v1, auto&&... vs) {
                              res.emplace(slot_arg_box<T0>::pack(std::forward<decltype(v0)>(v0)),
                                          slot_arg_box<T1>::pack(std::forward<decltype(v1)>(v1)),
                                          slot_arg_box<Ts>::pack(std::forward<decltype(vs)>(vs))...);
                            }));
    push(root);
    return unpack_all(*res);
  }
  template <typename Graph, typename Policy>
  static constexpr std::tuple<T0, T1, Ts...> run_on(Graph&& graph, Policy&& policy) {
    std::optional<packed_t> res{};
    frontier_for<Graph> f{};
    auto root = materialize(std::forward<Graph>(graph),
                            commit([&](auto&& v0, auto&& v1, auto&&... vs) {
                              res.emplace(slot_arg_box<T0>::pack(std::forward<decltype(v0)>(v0)),
                                          slot_arg_box<T1>::pack(std::forward<decltype(v1)>(v1)),
                                          slot_arg_box<Ts>::pack(std::forward<decltype(vs)>(vs))...);
                            }),
                            &f);
    push(root);
    drain(f, std::forward<Policy>(policy));
    return unpack_all(*res);
  }
};

template <typename Graph>
constexpr decltype(auto) eval(Graph&& graph) {
  return eval_runner<transfer_sig_t<Graph, sig<void()>>>::run(std::forward<Graph>(graph));
}

template <typename Graph, typename Policy>
constexpr decltype(auto) eval(Graph&& graph, Policy&& policy) {
  return eval_runner<transfer_sig_t<Graph, sig<void()>>>::run_on(
      std::forward<Graph>(graph),
      std::forward<Policy>(policy));
}

} // namespace waveduct
