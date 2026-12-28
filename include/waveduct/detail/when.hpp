//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

#include "route.hpp"

namespace waveduct {
namespace detail {

template <typename T>
struct SlotArgBox {
  using Stored = std::remove_cvref_t<T>;
  template <typename S>
  [[gnu::always_inline]] static constexpr Stored pack(S&& s) {
    return std::forward<S>(s);
  }
  [[gnu::always_inline]] static constexpr Stored&& unpack(Stored& s) noexcept { return std::move(s); }
};
template <typename T>
struct SlotArgBox<T&> {
  using Stored = T*;
  [[gnu::always_inline]] static constexpr T* pack(T& ref) noexcept { return std::addressof(ref); }
  [[gnu::always_inline]] static constexpr T& unpack(T* ptr) noexcept { return *ptr; }
};

} // namespace detail

template <typename... As>
concept ValidSlotPayload = (std::is_trivially_destructible_v<typename detail::SlotArgBox<As>::Stored> && ...);

namespace detail {

template <typename Branches, typename Pred = Unbound>
struct WhenNode {
  [[no_unique_address]] Branches branches;
  [[no_unique_address]] Pred pred{};
};
template <typename Branches, typename OldPred, typename NewPred>
constexpr auto chain(WhenNode<Branches, OldPred> curr, NewPred pred) {
  return WhenNode{curr.branches, left_associate(curr.pred, pred)};
}

template <typename D, typename... Args>
constexpr auto fork_duct(std::type_identity<D(Args...)>) {
  return std::type_identity<D(const std::remove_cvref_t<Args>&...)>{};
}
template <typename DFork, typename D0, typename... As>
  requires std::same_as<DFork, D0> && ValidSlotPayload<As...>
constexpr auto join_duct(std::type_identity<D0(As...)> d) {
  return d;
}
template <typename DFork,
          typename D0, typename... As,
          typename D1, typename... Bs,
          typename... Rest>
  requires std::same_as<DFork, D0> && std::same_as<DFork, D1> && ValidSlotPayload<As..., Bs...>
constexpr auto join_duct(std::type_identity<D0(As...)>, std::type_identity<D1(Bs...)>, Rest... rest) {
  return join_duct<DFork>(std::type_identity<DFork(As..., Bs...)>{}, rest...);
}
template <std::size_t... Is, typename... Subs, typename Pred, ValidDuct PreprocessInDuct>
  requires requires(const Pred& p, const Subs&... subs, PreprocessInDuct d) {
    join_duct<DuctDomain<decltype(pred_duct(p, d))>>(couple_duct(subs, fork_duct(pred_duct(p, d)))...);
  }
constexpr auto couple_duct(const WhenNode<ProductBox<std::index_sequence<Is...>, Subs...>, Pred>& curr, PreprocessInDuct preprocess_in_duct) {
  auto in_duct = pred_duct(curr.pred, preprocess_in_duct);
  auto branch_in_duct = fork_duct(in_duct);
  return join_duct<DuctDomain<decltype(in_duct)>>(couple_duct(curr.branches.template get<Is>(), branch_in_duct)...);
}

template <ValidDuct Duct>
struct DuctSlot;
template <typename D, typename... As>
  requires(sizeof...(As) >= 1) && ValidSlotPayload<As...>
struct DuctSlot<std::type_identity<D(As...)>> {
  using PackedTuple = std::tuple<typename SlotArgBox<As>::Stored...>;
  union Storage {
    char _{};
    PackedTuple data;
  } storage{};
  template <typename... Bs>
  constexpr void park(Bs&&... bs) {
    std::construct_at(std::addressof(storage.data), SlotArgBox<As>::pack(std::forward<Bs>(bs))...);
  }
  [[nodiscard]] constexpr PackedTuple take() noexcept {
    return std::move(storage.data);
  }
  template <typename Succ>
  static constexpr void push_taken(Succ& succ, PackedTuple& taken) {
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      push(succ, SlotArgBox<As>::unpack(std::get<Is>(taken))...);
    }(std::index_sequence_for<As...>{});
  }
};
template <typename D>
struct DuctSlot<std::type_identity<D()>> {
  using PackedTuple = std::tuple<>;
  constexpr void park() noexcept {}
  [[nodiscard]] constexpr PackedTuple take() noexcept { return {}; }
  template <typename Succ>
  static constexpr void push_taken(Succ& succ, PackedTuple&) {
    push(succ);
  }
};

template <typename Frame, std::size_t I>
struct JoinPort {
  Frame* owner;
  constexpr JoinPort operator()() const noexcept { return *this; }
};
template <typename Frame, std::size_t I>
[[gnu::always_inline]] constexpr JoinPort<Frame, I>& locate_join_port(JoinPort<Frame, I>& p) noexcept {
  return p;
}
template <typename Node>
  requires requires(Node& n) { n.downstream.value; }
[[gnu::always_inline]] constexpr auto& locate_join_port(Node& n) noexcept {
  return locate_join_port(n.downstream.value);
}
template <std::size_t... Is, typename... Subs, typename Pred, ValidDuct PreprocessInDuct>
consteval bool has_cut(std::type_identity<WhenNode<ProductBox<std::index_sequence<Is...>, Subs...>, Pred>>, PreprocessInDuct preprocess_in_duct) noexcept {
  using BranchInDuct = decltype(fork_duct(PredDuct<Pred, PreprocessInDuct>{}));
  return pred_has_cut(std::type_identity<Pred>{}, preprocess_in_duct) || (has_cut(std::type_identity<Subs>{}, BranchInDuct{}) || ...);
}
template <bool Async>
struct WhenState {
  [[nodiscard]] constexpr bool is_idle() const noexcept { return true; }
  [[nodiscard]] constexpr bool has_other_pending() const noexcept { return false; }
};
template <>
struct WhenState<true> {
  std::uint8_t pending{0};
  [[nodiscard]] constexpr bool is_idle() const noexcept { return pending == 0; }
  [[nodiscard]] constexpr bool has_other_pending() const noexcept { return pending > 1; }
};
template <ValidDuct InDuct, typename Succ, typename BranchesBox>
struct WhenFrame;
template <ValidDuct InDuct, typename Succ, std::size_t... Is, typename... Subs>
struct WhenFrame<InDuct, Succ, ProductBox<std::index_sequence<Is...>, Subs...>> {
  WhenFrame(const WhenFrame&) = delete;
  WhenFrame(WhenFrame&&) = delete;
  WhenFrame& operator=(const WhenFrame&) = delete;
  WhenFrame& operator=(WhenFrame&&) = delete;

  using BranchInDuct = decltype(fork_duct(InDuct{}));
  using OutDuct = decltype(join_duct<DuctDomain<InDuct>>(CoupledDuct<Subs, BranchInDuct>{}...));
  using Branches = ProductType<decltype(materialize(std::declval<Subs>(), JoinPort<WhenFrame, Is>{nullptr}, BranchInDuct{}))...>;
  using JoinSlots = ProductType<DuctSlot<CoupledDuct<Subs, BranchInDuct>>...>;

  Branches branches;
  [[no_unique_address]] JoinSlots join_slots{};
  [[no_unique_address]] SubobjectBox<Succ> downstream;

  static constexpr bool is_async = (has_cut(std::type_identity<Subs>{}, BranchInDuct{}) || ...);
  [[no_unique_address]] WhenState<is_async> state{};

  using BranchesBox = ProductBox<std::index_sequence<Is...>, Subs...>;
  template <typename MakeSucc>
  constexpr WhenFrame(BranchesBox in_branches, MakeSucc make_succ)
      : branches{{materialize(in_branches.template get<Is>(), JoinPort<WhenFrame, Is>{std::is_constant_evaluated() ? nullptr : this}, BranchInDuct{})}...},
        downstream{make_succ()} {}
  static constexpr std::size_t branch_count = sizeof...(Subs);
};

template <typename Branches, typename MakeSucc, ValidDuct InDuct>
constexpr auto materialize(WhenNode<Branches, Unbound> curr, MakeSucc make_succ, InDuct) {
  return WhenFrame<InDuct, decltype(make_succ()), Branches>(curr.branches, make_succ);
}
template <typename Branches, typename Pred, typename MakeSucc, ValidDuct PreprocessInDuct>
constexpr auto materialize(WhenNode<Branches, Pred> curr, MakeSucc make_succ, PreprocessInDuct preprocess_in_duct) {
  using InDuct = PredDuct<Pred, PreprocessInDuct>;
  return materialize(curr.pred, [br = curr.branches, make_succ] { return WhenFrame<InDuct, decltype(make_succ()), Branches>(br, make_succ); }, preprocess_in_duct);
}

template <ValidDuct InDuct, typename Succ, std::size_t... Is, typename... Subs, typename... Args>
constexpr void push(WhenFrame<InDuct, Succ, ProductBox<std::index_sequence<Is...>, Subs...>>& frame, Args&&... args) {
  using Frame = std::remove_reference_t<decltype(frame)>;
  if constexpr (Frame::is_async) {
    if (!frame.state.is_idle()) [[unlikely]] {
      trap(TrapReason::AdmitBusyViolation);
    }
    frame.state.pending = static_cast<std::uint8_t>(Frame::branch_count);
  }
  ([&] {
     auto& port = locate_join_port(frame.branches.template get<Is>());
     if (port.owner == nullptr) [[unlikely]] {
       port.owner = std::addressof(frame);
     }
   }(),
   ...);
  (push(frame.branches.template get<Is>(), std::as_const(args)...), ...);
}
template <ValidDuct InDuct, typename Succ, std::size_t... Is, typename... Subs>
constexpr void push_to_downstream(WhenFrame<InDuct, Succ, ProductBox<std::index_sequence<Is...>, Subs...>>& frame) {
  auto flat_vals = std::tuple_cat(frame.join_slots.template get<Is>().take()...);
  using OutDuct = typename std::remove_reference_t<decltype(frame)>::OutDuct;
  [&]<typename DOut, typename... OutTs>(std::type_identity<DOut(OutTs...)>) {
    [&]<std::size_t... Ks>(std::index_sequence<Ks...>) {
      push(frame.downstream.value, SlotArgBox<OutTs>::unpack(std::get<Ks>(flat_vals))...);
    }(std::index_sequence_for<OutTs...>{});
  }(OutDuct{});
}
template <ValidDuct InDuct, typename Succ, typename BranchesBox, std::size_t I, typename... Args>
constexpr void push(JoinPort<WhenFrame<InDuct, Succ, BranchesBox>, I>& port, Args&&... args) {
  using Frame = WhenFrame<InDuct, Succ, BranchesBox>;
  port.owner->join_slots.template get<I>().park(std::forward<Args>(args)...);
  if constexpr (Frame::is_async) {
    if (--port.owner->state.pending == 0) {
      push_to_downstream(*port.owner);
    }
  } else if constexpr (I + 1 == Frame::branch_count) {
    push_to_downstream(*port.owner);
  }
}

} // namespace detail

using detail::chain;
using detail::couple_duct;
using detail::has_cut;
using detail::materialize;
using detail::push;

template <typename... Subs>
  requires(sizeof...(Subs) >= 1) && (sizeof...(Subs) <= 255)
constexpr auto when(Subs... subs) {
  return detail::WhenNode{detail::ProductType<Subs...>{{subs}...}};
}

} // namespace waveduct
