//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:then;
import std;

// Linear causal morphism (`then`), execution domain tags (`Domain` / `Duct`),
// and dual compile-time wiring hooks (`chain`, `couple_duct`, `materialize`, `has_cut`).

namespace waveduct {

struct Unbound {};

// Left-associated AST node: stores only `pred` so `(a | b) | c` and `a | (b | c)`
// normalize to the exact same C++ type without carrying a `Succ` parameter.
template <typename Fn, typename Pred = Unbound>
struct ThenNode {
  [[no_unique_address]] Fn fn;
  [[no_unique_address]] Pred pred{};
};

export template <typename Fn>
constexpr auto then(Fn fn) {
  return ThenNode{fn};
}

template <typename NewPred>
constexpr auto left_associate(Unbound, NewPred pred) {
  return pred;
}
template <typename OldPred, typename NewPred>
constexpr auto left_associate(OldPred old_pred, NewPred pred) {
  return chain(old_pred, pred);
}
export template <typename Fn, typename OldPred, typename NewPred>
constexpr auto chain(ThenNode<Fn, OldPred> curr, NewPred pred) {
  return ThenNode{curr.fn, left_associate(curr.pred, pred)};
}
export constexpr auto operator|(auto pred, auto curr)
  requires requires { chain(curr, pred); }
{
  return chain(curr, pred);
}

export template <typename Pred, typename Fn>
constexpr auto then(Pred pred, Fn fn) {
  return pred | then(fn);
}

// Physical execution context descriptor (`core`, `thread`/ISR id, optional doorbell `notify`)
// paired with a logical cooperative `LaneId` (`Domain::lane<Id>`) on the same thread.
export struct DomainDesc {
  unsigned core = 0;
  unsigned thread = 0;
  void (*notify)() noexcept = nullptr;
};
export template <DomainDesc Desc, unsigned LaneId = 0>
struct Domain {
  static constexpr DomainDesc desc = Desc;
  static constexpr unsigned lane_id = LaneId;

  template <unsigned Id>
  using lane = Domain<Desc, Id>;
};

export template <typename T>
constexpr bool is_domain_v = false;
export template <DomainDesc Desc, unsigned LaneId>
constexpr bool is_domain_v<Domain<Desc, LaneId>> = true;
export template <typename T>
concept ValidDomain = is_domain_v<T>;

// Type-level duct signature `std::type_identity<Domain(Args...)>`, coupling the
// active execution domain with the in-flight value parameter pack.
export template <typename T>
constexpr bool is_duct_v = false;
export template <typename D, typename... Args>
  requires ValidDomain<D>
constexpr bool is_duct_v<std::type_identity<D(Args...)>> = true;
export template <typename T>
concept ValidDuct = is_duct_v<T>;
export template <typename Duct, typename... CallArgs>
concept DuctAccepts = ValidDuct<Duct> && std::invocable<typename Duct::type*, CallArgs...>;

// Compile-time duct coupling: walks back to the entry `Unbound` port and propagates
// `Domain(Args...)` forward; `void` returns eliminate to `D()`, while lvalue references are preserved.
template <typename Fn, typename D, typename... Args>
  requires std::invocable<Fn&, Args...>
constexpr auto then_duct(std::type_identity<D(Args...)>) {
  using R = std::invoke_result_t<Fn&, Args...>;
  if constexpr (std::is_void_v<R>) {
    return std::type_identity<D()>{};
  } else {
    return std::type_identity<D(std::conditional_t<std::is_lvalue_reference_v<R>, R, std::decay_t<R>>)>{};
  }
}
export template <ValidDuct PreprocessInDuct>
constexpr PreprocessInDuct pred_duct(const Unbound&, PreprocessInDuct d) noexcept {
  return d;
}
export template <typename Pred, ValidDuct PreprocessInDuct>
  requires(!std::same_as<Pred, Unbound>) && requires(const Pred& p, PreprocessInDuct d) {
    { couple_duct(p, d) } -> ValidDuct;
  }
constexpr auto pred_duct(const Pred& p, PreprocessInDuct d) {
  return couple_duct(p, d);
}
export template <typename Fn, typename Pred, ValidDuct PreprocessInDuct>
  requires requires(const Pred& p, PreprocessInDuct d) { then_duct<Fn>(pred_duct(p, d)); }
constexpr auto couple_duct(const ThenNode<Fn, Pred>& curr, PreprocessInDuct preprocess_in_duct) {
  return then_duct<Fn>(pred_duct(curr.pred, preprocess_in_duct));
}
export template <typename Pred, ValidDuct PreprocessInDuct>
using PredDuct = decltype(pred_duct(std::declval<const Pred&>(), PreprocessInDuct{}));
export template <typename Node, ValidDuct PreprocessInDuct>
using CoupledDuct = decltype(couple_duct(std::declval<const Node&>(), PreprocessInDuct{}));
export template <typename Node, typename PreprocessInDuct>
concept CanCouple = requires(const Node& n, PreprocessInDuct d) {
  { couple_duct(n, d) } -> ValidDuct;
};

// Backward prvalue materialization: passes a `MakeSucc` factory closure upstream so
// nested frames construct directly in place via C++17 guaranteed copy elision.
template <typename Fn, typename Succ>
struct ThenFrame {
  [[no_unique_address]] Fn fn;
  [[no_unique_address]] Succ downstream;
};
export struct EndSink {
  constexpr EndSink operator()() const noexcept { return {}; }
};
export template <typename Fn, typename MakeSucc, ValidDuct InDuct>
constexpr auto materialize(ThenNode<Fn, Unbound> curr, MakeSucc make_succ, InDuct) {
  return ThenFrame{curr.fn, make_succ()};
}
export template <typename Fn, typename Pred, typename MakeSucc, ValidDuct PreprocessInDuct>
constexpr auto materialize(ThenNode<Fn, Pred> curr, MakeSucc make_succ, PreprocessInDuct preprocess_in_duct) {
  return materialize(curr.pred, [fn = curr.fn, make_succ] { return ThenFrame{fn, make_succ()}; }, preprocess_in_duct);
}

export template <typename... Args>
constexpr void push(EndSink&, Args&&...) noexcept {}
export template <typename Fn, typename Succ, typename... Args>
constexpr void push(ThenFrame<Fn, Succ>& frame, Args&&... args) {
  if constexpr (std::is_void_v<std::invoke_result_t<Fn&, Args...>>) {
    frame.fn(std::forward<Args>(args)...);
    push(frame.downstream);
  } else {
    push(frame.downstream, frame.fn(std::forward<Args>(args)...));
  }
}

// Static cut query (`has_cut`): true iff any node in the subgraph materializes an
// execution/register cut (cross-domain `to` or intra-domain `yield`).
template <ValidDuct PreprocessInDuct>
consteval bool pred_has_cut(std::type_identity<Unbound>, PreprocessInDuct) noexcept {
  return false;
}
template <typename Pred, ValidDuct PreprocessInDuct>
  requires(!std::same_as<Pred, Unbound>) && requires(PreprocessInDuct d) { { has_cut(std::type_identity<Pred>{}, d) } -> std::same_as<bool>; }
consteval bool pred_has_cut(std::type_identity<Pred>, PreprocessInDuct d) noexcept {
  return has_cut(std::type_identity<Pred>{}, d);
}
export template <typename Fn, typename Pred, ValidDuct PreprocessInDuct>
consteval bool has_cut(std::type_identity<ThenNode<Fn, Pred>>, PreprocessInDuct preprocess_in_duct) noexcept {
  return pred_has_cut(std::type_identity<Pred>{}, preprocess_in_duct);
}

} // namespace waveduct
