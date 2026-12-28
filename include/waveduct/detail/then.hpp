//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

namespace waveduct {

struct DomainDesc {
  unsigned core = 0;
  unsigned thread = 0;
  void (*notify)() noexcept = nullptr;
};
template <DomainDesc Desc, unsigned LaneId = 0>
struct Domain {
  static constexpr DomainDesc desc = Desc;
  static constexpr unsigned lane_id = LaneId;

  template <unsigned Id>
  using lane = Domain<Desc, Id>;
};

template <typename T>
inline constexpr bool is_domain_v = false;
template <DomainDesc Desc, unsigned LaneId>
inline constexpr bool is_domain_v<Domain<Desc, LaneId>> = true;
template <typename T>
concept ValidDomain = is_domain_v<T>;

template <typename T>
inline constexpr bool is_duct_v = false;
template <typename D, typename... Args>
  requires ValidDomain<D>
inline constexpr bool is_duct_v<std::type_identity<D(Args...)>> = true;
template <typename T>
concept ValidDuct = is_duct_v<T>;
template <typename Duct, typename... CallArgs>
concept DuctAccepts = ValidDuct<Duct> && std::invocable<typename Duct::type*, CallArgs...>;

namespace detail {

struct Unbound {};

template <typename T, bool Empty = std::is_empty_v<T>>
struct SubobjectBox {
  T value;
};
template <typename T>
struct SubobjectBox<T, true> {
  [[no_unique_address]] T value;
};

template <typename Fn, typename Pred = Unbound>
struct ThenNode {
  [[no_unique_address]] Fn fn;
  [[no_unique_address]] Pred pred{};
};

template <typename NewPred>
constexpr auto left_associate(Unbound, NewPred pred) {
  return pred;
}
template <typename OldPred, typename NewPred>
constexpr auto left_associate(OldPred old_pred, NewPred pred) {
  return chain(old_pred, pred);
}
template <typename Fn, typename OldPred, typename NewPred>
constexpr auto chain(ThenNode<Fn, OldPred> curr, NewPred pred) {
  return ThenNode{curr.fn, left_associate(curr.pred, pred)};
}
constexpr auto operator|(auto pred, auto curr)
  requires requires { chain(curr, pred); }
{
  return chain(curr, pred);
}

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
template <ValidDuct PreprocessInDuct>
constexpr PreprocessInDuct pred_duct(const Unbound&, PreprocessInDuct d) noexcept {
  return d;
}
template <typename Pred, ValidDuct PreprocessInDuct>
  requires(!std::same_as<Pred, Unbound>) && requires(const Pred& p, PreprocessInDuct d) {
    { couple_duct(p, d) } -> ValidDuct;
  }
constexpr auto pred_duct(const Pred& p, PreprocessInDuct d) {
  return couple_duct(p, d);
}
template <typename Fn, typename Pred, ValidDuct PreprocessInDuct>
  requires requires(const Pred& p, PreprocessInDuct d) { then_duct<Fn>(pred_duct(p, d)); }
constexpr auto couple_duct(const ThenNode<Fn, Pred>& curr, PreprocessInDuct preprocess_in_duct) {
  return then_duct<Fn>(pred_duct(curr.pred, preprocess_in_duct));
}
template <typename Pred, ValidDuct PreprocessInDuct>
using PredDuct = decltype(pred_duct(std::declval<const Pred&>(), PreprocessInDuct{}));
template <typename Node, ValidDuct PreprocessInDuct>
using CoupledDuct = decltype(couple_duct(std::declval<const Node&>(), PreprocessInDuct{}));
template <typename Node, typename PreprocessInDuct>
concept CanCouple = requires(const Node& n, PreprocessInDuct d) {
  { couple_duct(n, d) } -> ValidDuct;
};

template <typename Fn, typename Succ>
struct ThenFrame {
  [[no_unique_address]] Fn fn;
  [[no_unique_address]] SubobjectBox<Succ> downstream;
};
struct EndSink {
  constexpr EndSink operator()() const noexcept { return {}; }
};
template <typename Fn, typename MakeSucc, ValidDuct InDuct>
constexpr auto materialize(ThenNode<Fn, Unbound> curr, MakeSucc make_succ, InDuct) {
  return ThenFrame<Fn, decltype(make_succ())>{curr.fn, {make_succ()}};
}
template <typename Fn, typename Pred, typename MakeSucc, ValidDuct PreprocessInDuct>
constexpr auto materialize(ThenNode<Fn, Pred> curr, MakeSucc make_succ, PreprocessInDuct preprocess_in_duct) {
  return materialize(curr.pred, [fn = curr.fn, make_succ] { return ThenFrame<Fn, decltype(make_succ())>{fn, {make_succ()}}; }, preprocess_in_duct);
}

template <typename... Args>
constexpr void push(EndSink&, Args&&...) noexcept {}
template <typename Fn, typename Succ, typename... Args>
constexpr void push(ThenFrame<Fn, Succ>& frame, Args&&... args) {
  if constexpr (std::is_void_v<std::invoke_result_t<Fn&, Args...>>) {
    frame.fn(std::forward<Args>(args)...);
    push(frame.downstream.value);
  } else {
    push(frame.downstream.value, frame.fn(std::forward<Args>(args)...));
  }
}

template <ValidDuct PreprocessInDuct>
consteval bool pred_has_cut(std::type_identity<Unbound>, PreprocessInDuct) noexcept {
  return false;
}
template <typename Pred, ValidDuct PreprocessInDuct>
  requires(!std::same_as<Pred, Unbound>) && requires(PreprocessInDuct d) { { has_cut(std::type_identity<Pred>{}, d) } -> std::same_as<bool>; }
consteval bool pred_has_cut(std::type_identity<Pred>, PreprocessInDuct d) noexcept {
  return has_cut(std::type_identity<Pred>{}, d);
}
template <typename Fn, typename Pred, ValidDuct PreprocessInDuct>
consteval bool has_cut(std::type_identity<ThenNode<Fn, Pred>>, PreprocessInDuct preprocess_in_duct) noexcept {
  return pred_has_cut(std::type_identity<Pred>{}, preprocess_in_duct);
}

} // namespace detail

using detail::CanCouple;
using detail::chain;
using detail::couple_duct;
using detail::CoupledDuct;
using detail::EndSink;
using detail::has_cut;
using detail::materialize;
using detail::operator|;
using detail::pred_duct;
using detail::PredDuct;
using detail::push;

template <typename Fn>
constexpr auto then(Fn fn) {
  return detail::ThenNode{fn};
}
template <typename Pred, typename Fn>
constexpr auto then(Pred pred, Fn fn) {
  return pred | then(fn);
}

} // namespace waveduct
