//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:when;
import std;
export import :route;

// SESE 1-to-N-to-1 parallel fork-join supernode (`when`).
// - Broadcasts inputs as `const T&...` across branches and flattens heterogeneous branch
//   outputs (`void()` branches act as unit elements).
// - Enforces SESE domain conservation (`DFork == DJoin`) so confluence requires zero atomics.
// - `DuctSlot` uses a discriminator-free `union` (requiring trivially destructible stored types).
// - Monochrome synchronous `WhenFrame` (`!is_async`) has 0 state bytes and triggers downstream
//   statically on the final branch (`I + 1 == branch_count`); async `WhenFrame` uses a 1-byte
//   `uint8_t pending` counter (up to 255 branches).

namespace waveduct {

template <typename Branches, typename Pred = Unbound>
struct WhenNode {
  [[no_unique_address]] Branches branches;
  [[no_unique_address]] Pred pred{};
};
export template <typename... Subs>
  requires(sizeof...(Subs) >= 1) && (sizeof...(Subs) <= 255)
constexpr auto when(Subs... subs) {
  return WhenNode{ProductType<Subs...>{{subs}...}};
}
export template <typename Branches, typename OldPred, typename NewPred>
constexpr auto chain(WhenNode<Branches, OldPred> curr, NewPred pred) {
  return WhenNode{curr.branches, left_associate(curr.pred, pred)};
}

// Slot value/reference adapter: values store inline; lvalue references collapse to `T*`.
template <typename T>
struct SlotArgBox {
  using Stored = std::remove_cvref_t<T>;
  template <typename S>
  static constexpr Stored pack(S&& s) {
    return std::forward<S>(s);
  }
  static constexpr Stored&& unpack(Stored& s) noexcept { return std::move(s); }
};
template <typename T>
struct SlotArgBox<T&> {
  using Stored = T*;
  static constexpr T* pack(T& ref) noexcept { return std::addressof(ref); }
  static constexpr T& unpack(T* ptr) noexcept { return *ptr; }
};

template <typename D, typename... Args>
constexpr auto fork_duct(std::type_identity<D(Args...)>) {
  return std::type_identity<D(const std::remove_cvref_t<Args>&...)>{};
}
export template <typename... As>
concept ValidSlotPayload = (std::is_trivially_destructible_v<typename SlotArgBox<As>::Stored> && ...);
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
export template <std::size_t... Is, typename... Subs, typename Pred, ValidDuct PreprocessInDuct>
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
export template <std::size_t... Is, typename... Subs, typename Pred, ValidDuct PreprocessInDuct>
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

  [[no_unique_address]] Branches branches;
  [[no_unique_address]] JoinSlots join_slots{};
  [[no_unique_address]] Succ downstream;

  static constexpr bool is_async = (has_cut(std::type_identity<Subs>{}, BranchInDuct{}) || ...);
  [[no_unique_address]] WhenState<is_async> state{};

  using BranchesBox = ProductBox<std::index_sequence<Is...>, Subs...>;
  // clang-format off
  template <typename MakeSucc>
  constexpr WhenFrame(
    BranchesBox branches,
    MakeSucc make_succ
  ) :
    branches{{materialize(branches.template get<Is>(), JoinPort<WhenFrame, Is>{this}, BranchInDuct{})}...},
    downstream(make_succ())
  {}
  // clang-format on
  static constexpr std::size_t branch_count = sizeof...(Subs);
};

export template <typename Branches, typename MakeSucc, ValidDuct InDuct>
constexpr auto materialize(WhenNode<Branches, Unbound> curr, MakeSucc make_succ, InDuct) {
  return WhenFrame<InDuct, decltype(make_succ()), Branches>(curr.branches, make_succ);
}
export template <typename Branches, typename Pred, typename MakeSucc, ValidDuct PreprocessInDuct>
constexpr auto materialize(WhenNode<Branches, Pred> curr, MakeSucc make_succ, PreprocessInDuct preprocess_in_duct) {
  using InDuct = PredDuct<Pred, PreprocessInDuct>;
  return materialize(curr.pred, [br = curr.branches, make_succ] { return WhenFrame<InDuct, decltype(make_succ()), Branches>(br, make_succ); }, preprocess_in_duct);
}

export template <ValidDuct InDuct, typename Succ, std::size_t... Is, typename... Subs, typename... Args>
constexpr void push(WhenFrame<InDuct, Succ, ProductBox<std::index_sequence<Is...>, Subs...>>& frame, Args&&... args) {
  using Frame = std::remove_reference_t<decltype(frame)>;
  if constexpr (Frame::is_async) {
    if (!frame.state.is_idle()) [[unlikely]] {
      trap(TrapReason::AdmitBusyViolation);
    }
    frame.state.pending = static_cast<std::uint8_t>(Frame::branch_count);
  }
  (push(frame.branches.template get<Is>(), std::as_const(args)...), ...);
}
template <ValidDuct InDuct, typename Succ, std::size_t... Is, typename... Subs>
constexpr void push_to_downstream(WhenFrame<InDuct, Succ, ProductBox<std::index_sequence<Is...>, Subs...>>& frame) {
  auto flat_vals = std::tuple_cat(frame.join_slots.template get<Is>().take()...);
  using OutDuct = typename std::remove_reference_t<decltype(frame)>::OutDuct;
  [&]<typename DOut, typename... OutTs>(std::type_identity<DOut(OutTs...)>) {
    [&]<std::size_t... Ks>(std::index_sequence<Ks...>) {
      push(frame.downstream, SlotArgBox<OutTs>::unpack(std::get<Ks>(flat_vals))...);
    }(std::index_sequence_for<OutTs...>{});
  }(OutDuct{});
}
export template <ValidDuct InDuct, typename Succ, typename BranchesBox, std::size_t I, typename... Args>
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

} // namespace waveduct
