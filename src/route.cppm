//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:route;
import std;
import :core;

// clang-format off

export namespace waveduct {

// ============================================================================
// 1. Select Primitives (1 -> 1-of-N Exclusive Dispatch): `select_port` / `select_sig`
// - The selector inspects arguments via `const T&...`; original value categories
//   and move-only ownership pass directly into the single selected branch.
// ============================================================================

template <typename Frame>
struct select_port {
  Frame* owner;
};

template <typename Selector, typename... Args>
concept valid_route_selector =
    std::invocable<Selector&, const std::remove_cvref_t<Args>&...> &&
    std::integral<std::remove_cvref_t<std::invoke_result_t<Selector&, const std::remove_cvref_t<Args>&...>>>;

template <typename Selector, typename... Args>
  requires valid_route_selector<Selector, Args...>
constexpr auto select_sig(sig<void(Args...)> s) {
  return s;
}

// ============================================================================
// 2. Merge Primitives (1-of-N -> 1 Homogeneous Confluence): `merge_port` / `merge_sig`
// - Enforces identical output signatures across all branches at compile time.
// ============================================================================

template <typename Frame>
struct merge_port {
  Frame* owner;
};

template <typename S0, typename... SRest>
  requires (std::same_as<S0, SRest> && ...)
constexpr auto merge_sig(S0 s0, SRest...) {
  return s0;
}

// ============================================================================
// 3. Immovable State Frame: `route_frame`
// - Requires neither staging slots nor counters; all branches and the shared
//   downstream continuation are materialized once in static/stack storage.
// ============================================================================

template <typename Pred, typename Selector, typename InSig>
consteval auto resolve_select_sig() {
  if constexpr (std::same_as<Pred, unbound>) {
    return select_sig<Selector>(InSig{});
  } else {
    return select_sig<Selector>(decltype(transfer_sig(std::declval<const Pred&>(), InSig{})){});
  }
}

template <typename InSig,
          typename Ctx,
          typename Selector,
          typename Pred,
          typename Succ,
          typename IndexSeq,
          typename... Subs>
struct route_frame;
template <typename InSig,
          typename Ctx,
          typename Selector,
          typename Pred,
          typename Succ,
          std::size_t... Is,
          typename... Subs>
struct route_frame<InSig, Ctx, Selector, Pred, Succ, std::index_sequence<Is...>, Subs...> {
  static constexpr bool has_upstream = !std::same_as<Pred, unbound>;
  static constexpr std::size_t branch_count = sizeof...(Subs);

  using select_sig_tag = decltype(resolve_select_sig<Pred, Selector, InSig>());
  using merge_sig_tag = decltype(merge_sig(decltype(transfer_sig(std::declval<const Subs&>(), select_sig_tag{})){}...));

  template <typename P>
  static consteval auto deduce_upstream() {
    if constexpr (std::same_as<P, unbound>) {
      return std::type_identity<unbound>{};
    } else {
      using up_t = decltype(materialize(std::declval<P>(), select_port<route_frame>{nullptr}, InSig{}, std::declval<Ctx>()));
      return std::type_identity<up_t>{};
    }
  }

  using upstream_t = typename decltype(deduce_upstream<Pred>())::type;
  using branches_t = product_type<decltype(materialize(std::declval<Subs>(), merge_port<route_frame>{nullptr}, select_sig_tag{}, std::declval<Ctx>()))...>;

  [[no_unique_address]] Selector selector;
  [[no_unique_address]] upstream_t upstream;
  [[no_unique_address]] branches_t branches;
  [[no_unique_address]] Succ downstream;

  template <typename PredSrc>
  constexpr auto init_upstream(PredSrc&& pred_src, Ctx ctx) {
    if constexpr (!has_upstream) {
      return unbound{};
    } else {
      return materialize(std::forward<PredSrc>(pred_src), select_port<route_frame>{this}, InSig{}, ctx);
    }
  }

  template <typename SelSrc, typename PredSrc, typename BranchesSrc, typename SuccSrc>
  constexpr route_frame(SelSrc&& sel_src, PredSrc&& pred_src, BranchesSrc&& branches_src, SuccSrc&& succ_src, Ctx ctx)
      : selector(std::forward<SelSrc>(sel_src)),
        upstream(init_upstream(std::forward<PredSrc>(pred_src), ctx)),
        branches{{materialize(std::forward<BranchesSrc>(branches_src).template get<Is>(),
                              merge_port<route_frame>{this},
                              select_sig_tag{},
                              ctx)}...},
        downstream(std::forward<SuccSrc>(succ_src)) {}

  route_frame(const route_frame&) = delete;
  route_frame(route_frame&&) = delete;
  route_frame& operator=(const route_frame&) = delete;
  route_frame& operator=(route_frame&&) = delete;
};

// ============================================================================
// 4. Forward Execution Actions: `select` / `merge` / `push`
// ============================================================================

template <typename InSig,
          typename Ctx,
          typename Selector,
          typename Pred,
          typename Succ,
          std::size_t... Is,
          typename... Subs,
          typename... Args>
constexpr void select(route_frame<InSig, Ctx, Selector, Pred, Succ, std::index_sequence<Is...>, Subs...>& frame, Args&&... args) {
  auto raw_idx = frame.selector(std::as_const(args)...);
  if constexpr (std::signed_integral<decltype(raw_idx)>) {
    if (raw_idx < 0) [[unlikely]] trap(trap_reason::route_out_of_range);
  }
  const auto target = static_cast<std::size_t>(raw_idx);
  const bool matched =
      ((Is == target
            ? (push(frame.branches.template get<Is>(), std::forward<Args>(args)...), true)
            : false) ||
       ...);
  if (!matched) [[unlikely]] trap(trap_reason::route_out_of_range);
}

template <typename InSig,
          typename Ctx,
          typename Selector,
          typename Pred,
          typename Succ,
          typename IndexSeq,
          typename... Subs,
          typename... Args>
constexpr void merge(route_frame<InSig, Ctx, Selector, Pred, Succ, IndexSeq, Subs...>& frame, Args&&... args) {
  push(frame.downstream, std::forward<Args>(args)...);
}

template <typename Frame, typename... Args>
constexpr void push(select_port<Frame>& port, Args&&... args) {
  select(*port.owner, std::forward<Args>(args)...);
}

template <typename Frame, typename... Args>
constexpr void push(merge_port<Frame>& port, Args&&... args) {
  merge(*port.owner, std::forward<Args>(args)...);
}

template <typename InSig,
          typename Ctx,
          typename Selector,
          typename Pred,
          typename Succ,
          typename IndexSeq,
          typename... Subs,
          typename... Args>
constexpr void push(route_frame<InSig, Ctx, Selector, Pred, Succ, IndexSeq, Subs...>& frame, Args&&... args) {
  if constexpr (frame.has_upstream) {
    push(frame.upstream, std::forward<Args>(args)...);
  } else {
    select(frame, std::forward<Args>(args)...);
  }
}

// ============================================================================
// 5. SESE Conditional Routing Supernode Descriptor: `route_node`
// ============================================================================

template <typename Selector, typename Branches, typename Pred = unbound, typename Succ = unbound>
struct route_node {
  [[no_unique_address]] Selector selector;
  [[no_unique_address]] Branches branches;
  [[no_unique_address]] Pred pred{};
  [[no_unique_address]] Succ succ{};
};

template <typename T>
inline constexpr bool is_unbound_route_v = false;
template <typename Selector, typename Branches, typename Pred>
inline constexpr bool is_unbound_route_v<route_node<Selector, Branches, Pred, unbound>> = true;

template <typename Selector, typename... Subs>
  requires(sizeof...(Subs) >= 1)
constexpr auto route(Selector&& selector, Subs&&... subs) {
  using sel_t = std::decay_t<Selector>;
  using box_t = product_type<std::decay_t<Subs>...>;
  return route_node<sel_t, box_t>{
      std::forward<Selector>(selector),
      box_t{{std::forward<Subs>(subs)}...}};
}

template <typename PredArg, typename Curr>
  requires is_unbound_route_v<std::remove_cvref_t<Curr>>
constexpr auto chain(PredArg&& pred, Curr&& curr) {
  using sel_t = decltype(curr.selector);
  using branches_t = decltype(curr.branches);
  using old_pred_t = decltype(curr.pred);
  if constexpr (std::same_as<old_pred_t, unbound>) {
    using new_pred_t = std::remove_cvref_t<PredArg>;
    return route_node<sel_t, branches_t, new_pred_t, unbound>{
        std::forward_like<Curr>(curr.selector),
        std::forward_like<Curr>(curr.branches),
        std::forward<PredArg>(pred),
        unbound{}};
  } else {
    auto next_pred = chain(std::forward<PredArg>(pred), std::forward_like<Curr>(curr.pred));
    return route_node<sel_t, branches_t, decltype(next_pred), unbound>{
        std::forward_like<Curr>(curr.selector),
        std::forward_like<Curr>(curr.branches),
        std::move(next_pred),
        unbound{}};
  }
}

template <typename Selector, std::size_t... Is, typename... Subs, typename Pred, typename Succ, typename InSig>
  requires requires {
    merge_sig(transfer_sig(std::declval<const Subs&>(), resolve_select_sig<Pred, Selector, InSig>())...);
  }
constexpr auto transfer_sig(
    const route_node<Selector, product_box<std::index_sequence<Is...>, Subs...>, Pred, Succ>& curr,
    InSig) {
  constexpr auto s_sig = resolve_select_sig<Pred, Selector, InSig>();
  return merge_sig(transfer_sig(curr.branches.template get<Is>(), s_sig)...);
}

template <typename Selector, std::size_t... Is, typename... Subs, typename Pred, typename Succ>
consteval auto max_frontier(
    const route_node<Selector, product_box<std::index_sequence<Is...>, Subs...>, Pred, Succ>&) {
  constexpr std::size_t pred_w = max_frontier_v<Pred>;
  constexpr std::size_t branches_w = std::max({max_frontier_v<Subs>...});
  return size_tag<(pred_w > branches_w ? pred_w : branches_w)>{};
}

template <std::size_t... Is, typename... Subs, typename Curr, typename SuccArg, typename InSig, typename Ctx>
constexpr auto materialize_route_impl(product_box<std::index_sequence<Is...>, Subs...>*,
                                      Curr&& curr,
                                      SuccArg&& succ,
                                      InSig,
                                      Ctx ctx) {
  using sel_t = decltype(curr.selector);
  using pred_t = decltype(curr.pred);
  using succ_t = std::remove_cvref_t<SuccArg>;
  using frame_t = route_frame<InSig, Ctx, sel_t, pred_t, succ_t, std::index_sequence<Is...>, Subs...>;
  return frame_t(std::forward_like<Curr>(curr.selector),
                 std::forward_like<Curr>(curr.pred),
                 std::forward_like<Curr>(curr.branches),
                 std::forward<SuccArg>(succ),
                 ctx);
}

template <typename Curr, typename SuccArg, typename InSig, typename Ctx>
  requires is_unbound_route_v<std::remove_cvref_t<Curr>>
constexpr auto materialize(Curr&& curr, SuccArg&& succ, InSig in_sig, Ctx ctx) {
  using branches_t = decltype(curr.branches);
  return materialize_route_impl(
      static_cast<branches_t*>(nullptr),
      std::forward<Curr>(curr),
      std::forward<SuccArg>(succ),
      in_sig,
      ctx);
}

} // namespace waveduct
