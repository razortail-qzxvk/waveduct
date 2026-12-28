//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

#include <concepts>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>

#include "extra.hpp"
#include "then.hpp"

namespace waveduct {
namespace detail {

template <typename Selector, typename Branches, typename Pred = Unbound>
struct RouteNode {
  [[no_unique_address]] Selector selector;
  [[no_unique_address]] Branches branches;
  [[no_unique_address]] Pred pred{};
};

template <std::size_t I, typename T, bool Empty = std::is_empty_v<T>>
struct IndexedBox {
  T value;
};
template <std::size_t I, typename T>
struct IndexedBox<I, T, true> {
  [[no_unique_address]] T value;
};
template <typename Seq, typename... Ts>
struct ProductBox;
template <std::size_t... Is, typename... Ts>
struct ProductBox<std::index_sequence<Is...>, Ts...> : IndexedBox<Is, Ts>... {
  template <std::size_t I, typename T, bool Empty>
  [[gnu::always_inline]] constexpr T& get(this IndexedBox<I, T, Empty>& self) noexcept {
    return self.value;
  }
  template <std::size_t I, typename T, bool Empty>
  [[gnu::always_inline]] constexpr const T& get(this const IndexedBox<I, T, Empty>& self) noexcept {
    return self.value;
  }
  template <typename Fn>
  [[gnu::always_inline]] constexpr decltype(auto) apply(Fn&& fn) & {
    return std::forward<Fn>(fn)(this->template get<Is>()...);
  }
  template <typename Fn>
  [[gnu::always_inline]] constexpr decltype(auto) apply(Fn&& fn) const& {
    return std::forward<Fn>(fn)(this->template get<Is>()...);
  }
  template <typename Fn>
  [[gnu::always_inline]] constexpr decltype(auto) apply(Fn&& fn) && {
    return std::forward<Fn>(fn)(std::move(this->template get<Is>())...);
  }
};
template <>
struct ProductBox<std::index_sequence<>> {
  template <typename Fn>
  [[gnu::always_inline]] constexpr decltype(auto) apply(Fn&& fn) const {
    return std::forward<Fn>(fn)();
  }
};
template <typename... Ts>
using ProductType = ProductBox<std::index_sequence_for<Ts...>, Ts...>;

template <typename Selector, typename Branches, typename OldPred, typename NewPred>
constexpr auto chain(RouteNode<Selector, Branches, OldPred> curr, NewPred pred) {
  return RouteNode{curr.selector, curr.branches, left_associate(curr.pred, pred)};
}

template <typename Selector, typename... Args>
concept ValidRouteSelector = [] {
  if constexpr (std::invocable<Selector&, const std::remove_cvref_t<Args>&...>) {
    using R = std::invoke_result_t<Selector&, const std::remove_cvref_t<Args>&...>;
    return std::integral<std::remove_cvref_t<R>>;
  } else {
    return false;
  }
}();
template <typename Selector, typename D, typename... Args>
  requires ValidRouteSelector<Selector, Args...>
constexpr auto check_selector(std::type_identity<D(Args...)> d) {
  return d;
}
template <typename Duct>
struct DuctDomainImpl;
template <typename D, typename... Args>
struct DuctDomainImpl<std::type_identity<D(Args...)>> {
  using Domain = D;
};
template <ValidDuct Duct>
using DuctDomain = typename DuctDomainImpl<std::remove_cvref_t<Duct>>::Domain;
template <ValidDomain DEntry, ValidDuct D0, ValidDuct... DRest>
  requires std::same_as<DEntry, DuctDomain<D0>> && (std::same_as<D0, DRest> && ...)
constexpr auto check_ducts(D0 d0, DRest...) {
  return d0;
}
template <typename Selector, std::size_t... Is, typename... Subs, typename Pred, ValidDuct PreprocessInDuct>
  requires requires(const Pred& pred, const Subs&... subs, PreprocessInDuct preprocess_in_duct) { check_ducts<DuctDomain<decltype(check_selector<Selector>(pred_duct(pred, preprocess_in_duct)))>>(couple_duct(subs, check_selector<Selector>(pred_duct(pred, preprocess_in_duct)))...); }
constexpr auto couple_duct(const RouteNode<Selector, ProductBox<std::index_sequence<Is...>, Subs...>, Pred>& curr, PreprocessInDuct preprocess_in_duct) {
  auto in_duct = pred_duct(curr.pred, preprocess_in_duct);
  auto branch_in_duct = check_selector<Selector>(in_duct);
  return check_ducts<DuctDomain<decltype(branch_in_duct)>>(couple_duct(curr.branches.template get<Is>(), branch_in_duct)...);
}

template <typename Frame>
struct MergePort {
  Frame* owner;
  constexpr MergePort operator()() const noexcept { return *this; }
};
template <typename Frame>
[[gnu::always_inline]] constexpr MergePort<Frame>& locate_merge_port(MergePort<Frame>& p) noexcept {
  return p;
}
template <typename Node>
  requires requires(Node& n) { n.downstream.value; }
[[gnu::always_inline]] constexpr auto& locate_merge_port(Node& n) noexcept {
  return locate_merge_port(n.downstream.value);
}
template <typename Selector, std::size_t... Is, typename... Subs, typename Pred, ValidDuct PreprocessInDuct>
consteval bool has_cut(std::type_identity<RouteNode<Selector, ProductBox<std::index_sequence<Is...>, Subs...>, Pred>>, PreprocessInDuct preprocess_in_duct) noexcept {
  using BranchInDuct = decltype(check_selector<Selector>(PredDuct<Pred, PreprocessInDuct>{}));
  return pred_has_cut(std::type_identity<Pred>{}, preprocess_in_duct) || (has_cut(std::type_identity<Subs>{}, BranchInDuct{}) || ...);
}
template <bool Async>
struct RouteState {
  [[nodiscard]] constexpr bool is_idle() const noexcept { return true; }
};
template <>
struct RouteState<true> {
  bool busy{false};
  [[nodiscard]] constexpr bool is_idle() const noexcept { return !busy; }
};
template <ValidDuct InDuct, typename Selector, typename Succ, typename BranchesBox>
struct RouteFrame;
template <ValidDuct InDuct, typename Selector, typename Succ, std::size_t... Is, typename... Subs>
struct RouteFrame<InDuct, Selector, Succ, ProductBox<std::index_sequence<Is...>, Subs...>> {
  RouteFrame(const RouteFrame&) = delete;
  RouteFrame(RouteFrame&&) = delete;
  RouteFrame& operator=(const RouteFrame&) = delete;
  RouteFrame& operator=(RouteFrame&&) = delete;

  using BranchInDuct = decltype(check_selector<Selector>(InDuct{}));
  using OutDuct = decltype(check_ducts<DuctDomain<BranchInDuct>>(CoupledDuct<Subs, BranchInDuct>{}...));
  using Branches = ProductType<decltype(materialize(std::declval<Subs>(), MergePort<RouteFrame>{nullptr}, BranchInDuct{}))...>;

  [[no_unique_address]] Selector selector;
  Branches branches;
  [[no_unique_address]] SubobjectBox<Succ> downstream;

  static constexpr bool is_async = (has_cut(std::type_identity<Subs>{}, BranchInDuct{}) || ...);
  [[no_unique_address]] RouteState<is_async> state{};

  using BranchesBox = ProductBox<std::index_sequence<Is...>, Subs...>;
  template <typename MakeSucc>
  constexpr RouteFrame(Selector sel, BranchesBox in_branches, MakeSucc make_succ)
      : selector(sel),
        branches{{materialize(in_branches.template get<Is>(), MergePort<RouteFrame>{std::is_constant_evaluated() ? nullptr : this}, BranchInDuct{})}...},
        downstream{make_succ()} {}
};

template <typename Selector, typename Branches, typename MakeSucc, ValidDuct InDuct>
constexpr auto materialize(RouteNode<Selector, Branches, Unbound> curr, MakeSucc make_succ, InDuct) {
  return RouteFrame<InDuct, Selector, decltype(make_succ()), Branches>(curr.selector, curr.branches, make_succ);
}
template <typename Selector, typename Branches, typename Pred, typename MakeSucc, ValidDuct PreprocessInDuct>
constexpr auto materialize(RouteNode<Selector, Branches, Pred> curr, MakeSucc make_succ, PreprocessInDuct preprocess_in_duct) {
  using InDuct = PredDuct<Pred, PreprocessInDuct>;
  return materialize(curr.pred, [sel = curr.selector, br = curr.branches, make_succ] { return RouteFrame<InDuct, Selector, decltype(make_succ()), Branches>(sel, br, make_succ); }, preprocess_in_duct);
}

template <ValidDuct InDuct, typename Selector, typename Succ, std::size_t... Is, typename... Subs, typename... Args>
constexpr void push(RouteFrame<InDuct, Selector, Succ, ProductBox<std::index_sequence<Is...>, Subs...>>& frame, Args&&... args) {
  using Frame = std::remove_reference_t<decltype(frame)>;
  if constexpr (Frame::is_async) {
    if (!frame.state.is_idle()) [[unlikely]] {
      trap(TrapReason::AdmitBusyViolation);
    }
  }
  auto idx = frame.selector(std::as_const(args)...);
  if constexpr (std::signed_integral<decltype(idx)>) {
    if (idx < 0) [[unlikely]]
      trap(TrapReason::RouteOutOfRange);
  }
  const auto target = static_cast<std::size_t>(idx);
  if constexpr (Frame::is_async) {
    frame.state.busy = true;
  }
  const bool matched =
      ((Is == target
            ? ([&] {
                 auto& port = locate_merge_port(frame.branches.template get<Is>());
                 if (port.owner == nullptr) [[unlikely]] {
                   port.owner = std::addressof(frame);
                 }
                 push(frame.branches.template get<Is>(), std::forward<Args>(args)...);
               }(),
               true)
            : false) ||
       ...);
  if (!matched) [[unlikely]]
    trap(TrapReason::RouteOutOfRange);
}
template <typename Frame, typename... Args>
constexpr void push(MergePort<Frame>& port, Args&&... args) {
  if constexpr (Frame::is_async) {
    port.owner->state.busy = false;
  }
  push(port.owner->downstream.value, std::forward<Args>(args)...);
}

template <typename T>
inline constexpr bool is_variant_v = false;
template <typename... Vs>
inline constexpr bool is_variant_v<std::variant<Vs...>> = true;

template <typename T>
concept ValidNode = requires(T node) { chain(node, Unbound{}); };

template <std::size_t BranchCount>
struct VariantIndexSelector {
  template <typename Var>
    requires is_variant_v<Var> && (std::variant_size_v<Var> == BranchCount)
  constexpr std::size_t operator()(const Var& v) const noexcept {
    return v.index();
  }
};

template <std::size_t I>
struct VariantArmUnpacker {
  template <typename Var>
  constexpr decltype(auto) operator()(Var&& v) const noexcept {
    return std::move(*std::get_if<I>(std::addressof(v)));
  }
};

} // namespace detail

using detail::chain;
using detail::couple_duct;
using detail::has_cut;
using detail::materialize;
using detail::push;

template <typename Selector, typename... Subs>
  requires(sizeof...(Subs) >= 1)
constexpr auto route(Selector selector, Subs... subs) {
  return detail::RouteNode{selector, detail::ProductType<Subs...>{{subs}...}};
}

template <detail::ValidNode... Subs>
  requires(sizeof...(Subs) >= 1)
constexpr auto match(Subs... subs) {
  constexpr std::size_t branch_count = sizeof...(Subs);
  return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
    return route(detail::VariantIndexSelector<branch_count>{}, (then(detail::VariantArmUnpacker<Is>{}) | subs)...);
  }(std::make_index_sequence<branch_count>{});
}

template <typename Selector, detail::ValidNode... Subs>
  requires(!detail::ValidNode<Selector>) && (sizeof...(Subs) >= 1)
constexpr auto match(Selector selector, Subs... subs) {
  return then(selector) | match(subs...);
}

} // namespace waveduct
