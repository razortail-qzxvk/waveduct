//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:then;

import std;
import :core;

export namespace waveduct {

// ============================================================================
// Linear Causal Transformation Node: `then`
// - Uses `[[no_unique_address]]` to eliminate empty callable/port overhead.
// - `materialize` returns a prvalue directly, preserving guaranteed copy elision
//   when wrapping immovable upstream or downstream frames.
// - `push` operates on lvalue node references in-place with stable addresses.
// ============================================================================

template <typename Fn, typename Pred = unbound, typename Succ = unbound>
struct then_node {
  [[no_unique_address]] Fn fn;
  [[no_unique_address]] Pred pred{};
  [[no_unique_address]] Succ succ{};
};

template <typename T>
inline constexpr bool is_unbound_then_v = false;
template <typename Fn, typename Pred>
inline constexpr bool is_unbound_then_v<then_node<Fn, Pred, unbound>> = true;

template <typename Fn>
constexpr auto then(Fn&& fn) {
  return then_node<std::decay_t<Fn>>{std::forward<Fn>(fn)};
}

template <typename Pred, typename Fn>
constexpr auto then(Pred&& pred, Fn&& fn) {
  return std::forward<Pred>(pred) | then(std::forward<Fn>(fn));
}

// Forward chaining (`Pred -> Curr`), valid prior to downstream materialization (`Succ == unbound`).
template <typename PredArg, typename Curr>
  requires is_unbound_then_v<std::remove_cvref_t<Curr>>
constexpr auto chain(PredArg&& pred, Curr&& curr) {
  using fn_t = decltype(curr.fn);
  using old_pred_t = decltype(curr.pred);
  if constexpr (std::same_as<old_pred_t, unbound>) {
    using new_pred_t = std::remove_cvref_t<PredArg>;
    return then_node<fn_t, new_pred_t, unbound>{std::forward_like<Curr>(curr.fn), std::forward<PredArg>(pred), unbound{}};
  } else {
    auto next_pred = chain(std::forward<PredArg>(pred), std::forward_like<Curr>(curr.pred));
    return then_node<fn_t, decltype(next_pred), unbound>{std::forward_like<Curr>(curr.fn), std::move(next_pred), unbound{}};
  }
}

// Backward materialization (`Curr <- Succ`), folding downstream continuations toward the entry port.
template <typename Curr, typename SuccArg, typename InSig, typename Ctx>
  requires is_unbound_then_v<std::remove_cvref_t<Curr>>
constexpr auto materialize(Curr&& curr, SuccArg&& succ, InSig in_sig, Ctx ctx) {
  using fn_t = decltype(curr.fn);
  using old_pred_t = decltype(curr.pred);
  using bound_t = then_node<fn_t, unbound, std::remove_cvref_t<SuccArg>>;
  if constexpr (std::same_as<old_pred_t, unbound>) {
    return bound_t{std::forward_like<Curr>(curr.fn), unbound{}, std::forward<SuccArg>(succ)};
  } else {
    return materialize(std::forward_like<Curr>(curr.pred), bound_t{std::forward_like<Curr>(curr.fn), unbound{}, std::forward<SuccArg>(succ)}, in_sig, ctx);
  }
}

// Preserves lvalue references (`R&`) for zero-copy workspace threading while decaying values/rvalues.
template <typename R>
using then_out_t = std::conditional_t<std::is_lvalue_reference_v<R>, R, std::decay_t<R>>;

template <typename Fn, typename... Args>
  requires std::invocable<Fn&, Args...>
constexpr auto then_map_sig(sig<void(Args...)>) {
  using R = std::invoke_result_t<Fn&, Args...>;
  if constexpr (std::is_void_v<R>) {
    return sig<void()>{};
  } else {
    return sig<void(then_out_t<R>)>{};
  }
}

template <typename Fn, typename Pred, typename InSig>
concept valid_then_sig =
    (std::same_as<Pred, unbound> && requires(InSig s) { then_map_sig<Fn>(s); }) ||
    (!std::same_as<Pred, unbound> && requires(const Pred& p, InSig s) {
      then_map_sig<Fn>(transfer_sig(p, s));
    });

template <typename Fn, typename Pred, typename Succ, typename InSig>
  requires valid_then_sig<Fn, Pred, InSig>
constexpr auto transfer_sig(const then_node<Fn, Pred, Succ>& curr, InSig in_sig) {
  if constexpr (std::same_as<Pred, unbound>) {
    return then_map_sig<Fn>(in_sig);
  } else {
    return then_map_sig<Fn>(transfer_sig(curr.pred, in_sig));
  }
}

template <typename Fn, typename Pred, typename Succ>
consteval auto max_frontier(const then_node<Fn, Pred, Succ>&) {
  return size_tag<max_frontier_v<Pred>>{};
}

template <typename Fn, typename Pred, typename Succ, typename... Args>
  requires(!std::same_as<Succ, unbound>)
constexpr void push(then_node<Fn, Pred, Succ>& curr, Args&&... args) {
  if constexpr (std::is_void_v<std::invoke_result_t<Fn&, Args...>>) {
    curr.fn(std::forward<Args>(args)...);
    push(curr.succ);
  } else {
    push(curr.succ, curr.fn(std::forward<Args>(args)...));
  }
}

} // namespace waveduct
