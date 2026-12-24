//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:when;
import std;
import :core;

// clang-format off

export namespace waveduct {

// ============================================================================
// 1. Fork Primitives (1 -> N Broadcast): `fork_port` / `fork_sig` / `fork_storage`
// - Pins incoming rvalues inside `when_frame` for the duration of the wave and
//   borrows them as `const T&` across all branches (supporting move-only payloads
//   without `std::shared_ptr` or heap reference counting).
// ============================================================================

template <typename Frame>
struct fork_port {
  Frame* owner;
};

template <typename... Args>
constexpr auto fork_sig(sig<void(Args...)>) {
  return sig<void(const std::remove_cvref_t<Args>&...)>{};
}

template <typename Arg>
struct fork_pin_box {
  using stored_t = std::remove_cvref_t<Arg>;
  template <typename Src>
  static constexpr stored_t pack(Src&& src) { return std::forward<Src>(src); }
  static constexpr const stored_t& borrow(const stored_t& s) noexcept { return s; }
};

template <typename U>
struct fork_pin_box<U&> {
  using stored_t = const std::remove_reference_t<U>*;
  static constexpr stored_t pack(const U& ref) noexcept { return std::addressof(ref); }
  static constexpr const std::remove_reference_t<U>& borrow(stored_t ptr) noexcept { return *ptr; }
};

template <typename RawInSigTag>
struct fork_storage {
  constexpr void reset() noexcept {}
};
template <typename A0, typename... As>
struct fork_storage<sig<void(A0, As...)>> {
  std::optional<std::tuple<typename fork_pin_box<A0>::stored_t,
                           typename fork_pin_box<As>::stored_t...>> saved{};

  template <typename B0, typename... Bs>
  constexpr void pin(B0&& b0, Bs&&... bs) {
    saved.emplace(fork_pin_box<A0>::pack(std::forward<B0>(b0)),
                  fork_pin_box<As>::pack(std::forward<Bs>(bs))...);
  }

  template <typename Fn>
  constexpr void with_borrowed(Fn&& fn) const {
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      fn(fork_pin_box<A0>::borrow(std::get<0>(*saved)),
         fork_pin_box<As>::borrow(std::get<Is + 1>(*saved))...);
    }(std::index_sequence_for<As...>{});
  }

  constexpr void reset() noexcept {
    saved.reset();
  }
};

// ============================================================================
// 2. Join Primitives (N -> 1 Confluence): `join_port` / `join_sig` / `join_slot` / `join_counter`
// - Flattens branch outputs in declaration order; `void()` branches act as unit elements.
// ============================================================================

template <typename Frame, std::size_t I>
struct join_port {
  Frame* owner;
};

constexpr auto join_sig() { return sig<void()>{}; }
template <typename... As>
constexpr auto join_sig(sig<void(As...)> s) { return s; }
template <typename... As, typename... Bs, typename... Rest>
constexpr auto join_sig(sig<void(As...)>, sig<void(Bs...)>, Rest... rest) {
  return join_sig(sig<void(As..., Bs...)>{}, rest...);
}

template <typename Sig>
struct join_slot;
template <>
struct join_slot<void()> {
  constexpr void store() noexcept {}
  constexpr auto take_refs() noexcept { return std::tuple<>{}; }
  constexpr void reset() noexcept {}
};
template <typename... Ts>
struct join_slot<void(Ts...)> {
  std::optional<std::tuple<typename slot_arg_box<Ts>::stored_t...>> data{};
  template <typename... Args>
  constexpr void store(Args&&... args) {
    data.emplace(slot_arg_box<Ts>::pack(std::forward<Args>(args))...);
  }
  constexpr auto take_refs() noexcept {
    return std::apply([](auto&... xs) { return std::forward_as_tuple(std::move(xs)...); }, *data);
  }
  constexpr void reset() noexcept {
    data.reset();
  }
};

struct join_counter {
  std::size_t count{0};
  constexpr void init(std::size_t n) noexcept { count = n; }
  constexpr bool arrive() noexcept { return --count == 0; }
};

// ============================================================================
// 3. Immovable State Frame: `when_frame`
// - Anchors upstream, all branches, downstream, fork storage, and join slots
//   contiguously in static/stack memory with self-referential port pointers (`this`).
// ============================================================================

template <typename Pred, typename InSig>
consteval auto resolve_raw_fork_in_sig() {
  if constexpr (std::same_as<Pred, unbound>) {
    return InSig{};
  } else {
    return decltype(transfer_sig(std::declval<const Pred&>(), InSig{})){};
  }
}

template <typename InSig,
          typename Ctx,
          typename Pred,
          typename Succ,
          typename IndexSeq,
          typename... Subs>
struct when_frame;
template <typename InSig,
          typename Ctx,
          typename Pred,
          typename Succ,
          std::size_t... Is,
          typename... Subs>
struct when_frame<InSig, Ctx, Pred, Succ, std::index_sequence<Is...>, Subs...> {
  static constexpr bool has_upstream = !std::same_as<Pred, unbound>;
  static constexpr std::size_t branch_count = sizeof...(Subs);

  using raw_in_sig_tag = decltype(resolve_raw_fork_in_sig<Pred, InSig>());
  using fork_sig_tag = decltype(fork_sig(raw_in_sig_tag{}));

  template <typename P>
  static consteval auto deduce_upstream() {
    if constexpr (std::same_as<P, unbound>) {
      return std::type_identity<unbound>{};
    } else {
      using up_t = decltype(materialize(std::declval<P>(), fork_port<when_frame>{nullptr}, InSig{}, std::declval<Ctx>()));
      return std::type_identity<up_t>{};
    }
  }

  using upstream_t = typename decltype(deduce_upstream<Pred>())::type;
  using branches_t = product_type<decltype(materialize(std::declval<Subs>(), join_port<when_frame, Is>{nullptr}, fork_sig_tag{}, std::declval<Ctx>()))...>;
  using join_slots_t = product_type<join_slot<transfer_sig_t<Subs, fork_sig_tag>>...>;
  using out_sig_tag = decltype(join_sig(sig<transfer_sig_t<Subs, fork_sig_tag>>{}...));

  [[no_unique_address]] upstream_t upstream;
  [[no_unique_address]] branches_t branches;
  [[no_unique_address]] Succ downstream;
  [[no_unique_address]] fork_storage<raw_in_sig_tag> fork_ctx{};
  [[no_unique_address]] join_slots_t join_slots{};
  join_counter join_barrier{};

  template <typename PredSrc>
  constexpr auto init_upstream(PredSrc&& pred_src, Ctx ctx) {
    if constexpr (!has_upstream) {
      return unbound{};
    } else {
      return materialize(std::forward<PredSrc>(pred_src), fork_port<when_frame>{this}, InSig{}, ctx);
    }
  }

  template <typename PredSrc, typename BranchesSrc, typename SuccSrc>
  constexpr when_frame(PredSrc&& pred_src, BranchesSrc&& branches_src, SuccSrc&& succ_src, Ctx ctx)
      : upstream(init_upstream(std::forward<PredSrc>(pred_src), ctx)),
        branches{{materialize(std::forward<BranchesSrc>(branches_src).template get<Is>(),
                              join_port<when_frame, Is>{this},
                              fork_sig_tag{},
                              ctx)}...},
        downstream(std::forward<SuccSrc>(succ_src)) {}

  when_frame(const when_frame&) = delete;
  when_frame(when_frame&&) = delete;
  when_frame& operator=(const when_frame&) = delete;
  when_frame& operator=(when_frame&&) = delete;
};

// ============================================================================
// 4. Forward Execution Actions: `fork` / `join` / `push`
// ============================================================================

template <typename InSig,
          typename Ctx,
          typename Pred,
          typename Succ,
          std::size_t... Is,
          typename... Subs>
constexpr void join_arrive(when_frame<InSig, Ctx, Pred, Succ, std::index_sequence<Is...>, Subs...>& frame) {
  if (!frame.join_barrier.arrive()) return;
  // Extract branch outputs into a local stack tuple and immediately reset `fork_ctx`
  // and all `join_slots` prior to invoking `downstream`, preventing idle cross-wave
  // resource retention and ensuring safe tail-reentrant `push(board, ...)` from `commit`.
  auto flat_vals = std::apply(
      [](auto&&... elems) {
        return std::tuple<std::remove_cvref_t<decltype(elems)>...>(std::forward<decltype(elems)>(elems)...);
      },
      std::tuple_cat(frame.join_slots.template get<Is>().take_refs()...));
  frame.fork_ctx.reset();
  (frame.join_slots.template get<Is>().reset(), ...);
  using out_sig_tag = typename std::remove_reference_t<decltype(frame)>::out_sig_tag;
  [&]<typename... OutTs>(sig<void(OutTs...)>) {
    [&]<std::size_t... Ks>(std::index_sequence<Ks...>) {
      push(frame.downstream, slot_arg_box<OutTs>::unpack(std::get<Ks>(flat_vals))...);
    }(std::index_sequence_for<OutTs...>{});
  }(out_sig_tag{});
}

template <typename InSig,
          typename Ctx,
          typename Pred,
          typename Succ,
          std::size_t... Is,
          typename... Subs,
          typename... Args>
constexpr void fork(when_frame<InSig, Ctx, Pred, Succ, std::index_sequence<Is...>, Subs...>& frame, Args&&... args) {
  frame.join_barrier.init(frame.branch_count + 1);
  if constexpr (sizeof...(Args) == 0) {
    (push(frame.branches.template get<Is>()), ...);
  } else {
    frame.fork_ctx.pin(std::forward<Args>(args)...);
    frame.fork_ctx.with_borrowed([&](const auto&... pinned_args) {
      (push(frame.branches.template get<Is>(), pinned_args...), ...);
    });
  }
  join_arrive(frame);
}

template <std::size_t I,
          typename InSig,
          typename Ctx,
          typename Pred,
          typename Succ,
          typename IndexSeq,
          typename... Subs,
          typename... Args>
constexpr void join(when_frame<InSig, Ctx, Pred, Succ, IndexSeq, Subs...>& frame, Args&&... args) {
  frame.join_slots.template get<I>().store(std::forward<Args>(args)...);
  join_arrive(frame);
}

template <typename Frame, typename... Args>
constexpr void push(fork_port<Frame>& port, Args&&... args) {
  fork(*port.owner, std::forward<Args>(args)...);
}

template <typename Frame, std::size_t I, typename... Args>
constexpr void push(join_port<Frame, I>& port, Args&&... args) {
  join<I>(*port.owner, std::forward<Args>(args)...);
}

template <typename InSig,
          typename Ctx,
          typename Pred,
          typename Succ,
          typename IndexSeq,
          typename... Subs,
          typename... Args>
constexpr void push(when_frame<InSig, Ctx, Pred, Succ, IndexSeq, Subs...>& frame, Args&&... args) {
  if constexpr (frame.has_upstream) {
    push(frame.upstream, std::forward<Args>(args)...);
  } else {
    fork(frame, std::forward<Args>(args)...);
  }
}

// ============================================================================
// 5. SESE Parallel Supernode Descriptor: `when_node`
// - Unifies multi-source confluence and 1-to-N-to-1 diamond fork-join topologies.
// ============================================================================

template <typename Branches, typename Pred = unbound, typename Succ = unbound>
struct when_node {
  [[no_unique_address]] Branches branches;
  [[no_unique_address]] Pred pred{};
  [[no_unique_address]] Succ succ{};
};

template <typename T>
inline constexpr bool is_unbound_when_v = false;
template <typename Branches, typename Pred>
inline constexpr bool is_unbound_when_v<when_node<Branches, Pred, unbound>> = true;

template <typename... Subs>
  requires(sizeof...(Subs) >= 1)
constexpr auto when(Subs&&... subs) {
  using box_t = product_type<std::decay_t<Subs>...>;
  return when_node<box_t>{box_t{{std::forward<Subs>(subs)}...}};
}

template <typename PredArg, typename Curr>
  requires is_unbound_when_v<std::remove_cvref_t<Curr>>
constexpr auto chain(PredArg&& pred, Curr&& curr) {
  using branches_t = decltype(curr.branches);
  using old_pred_t = decltype(curr.pred);
  if constexpr (std::same_as<old_pred_t, unbound>) {
    using new_pred_t = std::remove_cvref_t<PredArg>;
    return when_node<branches_t, new_pred_t, unbound>{
        std::forward_like<Curr>(curr.branches),
        std::forward<PredArg>(pred),
        unbound{}};
  } else {
    auto next_pred = chain(std::forward<PredArg>(pred), std::forward_like<Curr>(curr.pred));
    return when_node<branches_t, decltype(next_pred), unbound>{
        std::forward_like<Curr>(curr.branches),
        std::move(next_pred),
        unbound{}};
  }
}

template <std::size_t... Is, typename... Subs, typename Pred, typename Succ, typename InSig>
  requires ((std::same_as<Pred, unbound> && requires {
               join_sig(transfer_sig(std::declval<const Subs&>(), fork_sig(InSig{}))...);
             }) ||
            (!std::same_as<Pred, unbound> && requires(const Pred& p, InSig s) {
               join_sig(transfer_sig(std::declval<const Subs&>(), fork_sig(transfer_sig(p, s)))...);
             }))
constexpr auto transfer_sig(
    const when_node<product_box<std::index_sequence<Is...>, Subs...>, Pred, Succ>& curr,
    InSig in_sig) {
  auto f_sig = [&] {
    if constexpr (std::same_as<Pred, unbound>) {
      return fork_sig(in_sig);
    } else {
      return fork_sig(transfer_sig(curr.pred, in_sig));
    }
  }();
  return join_sig(transfer_sig(curr.branches.template get<Is>(), f_sig)...);
}

template <std::size_t... Is, typename... Subs, typename Pred, typename Succ>
consteval auto max_frontier(
    const when_node<product_box<std::index_sequence<Is...>, Subs...>, Pred, Succ>&) {
  constexpr std::size_t pred_w = max_frontier_v<Pred>;
  constexpr std::size_t branches_w = (max_frontier_v<Subs> + ...);
  return size_tag<(pred_w > branches_w ? pred_w : branches_w)>{};
}

template <std::size_t... Is, typename... Subs, typename Curr, typename SuccArg, typename InSig, typename Ctx>
constexpr auto materialize_when_impl(product_box<std::index_sequence<Is...>, Subs...>*,
                                     Curr&& curr,
                                     SuccArg&& succ,
                                     InSig,
                                     Ctx ctx) {
  using pred_t = decltype(curr.pred);
  using succ_t = std::remove_cvref_t<SuccArg>;
  using frame_t = when_frame<InSig, Ctx, pred_t, succ_t, std::index_sequence<Is...>, Subs...>;
  return frame_t(std::forward_like<Curr>(curr.pred),
                 std::forward_like<Curr>(curr.branches),
                 std::forward<SuccArg>(succ),
                 ctx);
}

template <typename Curr, typename SuccArg, typename InSig, typename Ctx>
  requires is_unbound_when_v<std::remove_cvref_t<Curr>>
constexpr auto materialize(Curr&& curr, SuccArg&& succ, InSig in_sig, Ctx ctx) {
  using branches_t = decltype(curr.branches);
  return materialize_when_impl(
      static_cast<branches_t*>(nullptr),
      std::forward<Curr>(curr),
      std::forward<SuccArg>(succ),
      in_sig,
      ctx);
}

} // namespace waveduct
