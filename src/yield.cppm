//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:yield;
import std;
import :core;
import :frontier;

// clang-format off

export namespace waveduct {

// ============================================================================
// 1. Wavefront Suspension Slot & Compile-Time Payload Size Fuse: `yield_slot`
// - Parks value payloads by move; parks lvalue references (`U&`) as pointers (`U*`).
// - Enforces `max_yield_slot_bytes` (`4 * sizeof(void*)`: 16 B on 32-bit MCUs,
//   32 B on 64-bit hosts) at compile time to prevent silent static RAM bloat unless
//   explicitly opted in via `allow_large_yield_v<T>`.
// ============================================================================

inline constexpr std::size_t max_yield_slot_bytes = 4 * sizeof(void*);

template <typename T>
inline constexpr bool allow_large_yield_v = false;

template <typename A>
inline constexpr std::size_t unexempt_yield_arg_bytes_v =
    allow_large_yield_v<std::remove_cvref_t<A>>
        ? 0uz
        : sizeof(typename slot_arg_box<A>::stored_t);

template <typename... As>
concept valid_yield_payload =
    ((unexempt_yield_arg_bytes_v<As> + ... + 0uz) <= max_yield_slot_bytes);

template <typename SigTag>
inline constexpr bool is_valid_yield_sig_v = false;
template <typename... As>
inline constexpr bool is_valid_yield_sig_v<sig<void(As...)>> = valid_yield_payload<As...>;

template <typename Pred, typename InSig>
concept valid_yield_upstream =
    (std::same_as<Pred, unbound> && is_valid_yield_sig_v<InSig>) ||
    (!std::same_as<Pred, unbound> &&
     requires(const Pred& p, InSig s) {
       requires is_valid_yield_sig_v<decltype(transfer_sig(p, s))>;
     });

template <typename ArriveSigTag>
struct yield_slot;

template <>
struct yield_slot<sig<void()>> {
  constexpr void park() noexcept {}
  template <typename Succ>
  constexpr void resume_into(Succ& succ) {
    push(succ);
  }
};

template <typename... As>
struct yield_slot<sig<void(As...)>> {
  static_assert(valid_yield_payload<As...>,
                "yield_slot payload exceeds max_yield_slot_bytes (4 * sizeof(void*)); "
                "pass large workspaces by lvalue reference (T&) or specialize allow_large_yield_v<T>.");

  std::optional<std::tuple<typename slot_arg_box<As>::stored_t...>> data{};

  template <typename... Bs>
  constexpr void park(Bs&&... bs) {
    data.emplace(slot_arg_box<As>::pack(std::forward<Bs>(bs))...);
  }

  template <typename Succ>
  constexpr void resume_into(Succ& succ) {
    auto taken = std::move(*data);
    data.reset();
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      push(succ, slot_arg_box<As>::unpack(std::get<Is>(taken))...);
    }(std::index_sequence_for<As...>{});
  }
};

// ============================================================================
// 2. Materialized Suspension Point: `yield_bound` (Inline in graph frame, 0 heap)
// ============================================================================

template <typename HostPtr, typename ArriveSigTag, typename Succ>
struct yield_bound {
  HostPtr host;
  [[no_unique_address]] yield_slot<ArriveSigTag> slot{};
  [[no_unique_address]] Succ succ;

  static constexpr void resume_thunk(void* ptr) {
    auto* self = static_cast<yield_bound*>(ptr);
    self->slot.resume_into(self->succ);
  }
};

template <typename HostPtr, typename ArriveSigTag, typename Succ, typename... Args>
constexpr void push(yield_bound<HostPtr, ArriveSigTag, Succ>& curr, Args&&... args) {
  curr.slot.park(std::forward<Args>(args)...);
  curr.host->enqueue(frontier_task{
      &yield_bound<HostPtr, ArriveSigTag, Succ>::resume_thunk,
      static_cast<void*>(std::addressof(curr))});
}

// ============================================================================
// 3. Cooperative Wavefront Handoff Node: `yield_node`
// - When materialized without a host (`Ctx == unbound`): evaporates completely
//   at compile time into a zero-byte pass-through waveguide.
// - When materialized with a host (`Ctx == frontier<Cap>*`): embeds an inline
//   `yield_slot` and hands execution back to the `frontier` runway.
// ============================================================================

template <typename Pred = unbound, typename Succ = unbound>
struct yield_node {
  [[no_unique_address]] Pred pred{};
  [[no_unique_address]] Succ succ{};
};

template <typename T>
inline constexpr bool is_unbound_yield_v = false;
template <typename Pred>
inline constexpr bool is_unbound_yield_v<yield_node<Pred, unbound>> = true;

constexpr auto yield() noexcept {
  return yield_node<>{};
}

template <typename Pred>
constexpr auto yield(Pred&& pred) {
  return std::forward<Pred>(pred) | yield();
}

template <typename PredArg, typename Curr>
  requires is_unbound_yield_v<std::remove_cvref_t<Curr>>
constexpr auto chain(PredArg&& pred, Curr&& curr) {
  using old_pred_t = decltype(curr.pred);
  if constexpr (std::same_as<old_pred_t, unbound>) {
    using new_pred_t = std::remove_cvref_t<PredArg>;
    return yield_node<new_pred_t, unbound>{std::forward<PredArg>(pred), unbound{}};
  } else {
    auto next_pred = chain(std::forward<PredArg>(pred), std::forward_like<Curr>(curr.pred));
    return yield_node<decltype(next_pred), unbound>{std::move(next_pred), unbound{}};
  }
}

template <typename Pred, typename InSig>
consteval auto resolve_yield_arrive_sig() {
  if constexpr (std::same_as<Pred, unbound>) {
    return InSig{};
  } else {
    return decltype(transfer_sig(std::declval<const Pred&>(), InSig{})){};
  }
}

template <typename Curr, typename SuccArg, typename InSig, typename Ctx>
  requires is_unbound_yield_v<std::remove_cvref_t<Curr>>
constexpr auto materialize(Curr&& curr, SuccArg&& succ, InSig in_sig, Ctx ctx) {
  using old_pred_t = decltype(curr.pred);
  if constexpr (std::same_as<Ctx, unbound>) {
    if constexpr (std::same_as<old_pred_t, unbound>) {
      return std::forward<SuccArg>(succ);
    } else {
      return materialize(std::forward_like<Curr>(curr.pred), std::forward<SuccArg>(succ), in_sig, ctx);
    }
  } else {
    using arrive_sig_tag = decltype(resolve_yield_arrive_sig<old_pred_t, InSig>());
    using bound_t = yield_bound<Ctx, arrive_sig_tag, std::remove_cvref_t<SuccArg>>;
    if constexpr (std::same_as<old_pred_t, unbound>) {
      return bound_t{ctx, {}, std::forward<SuccArg>(succ)};
    } else {
      return materialize(
          std::forward_like<Curr>(curr.pred),
          bound_t{ctx, {}, std::forward<SuccArg>(succ)},
          in_sig,
          ctx);
    }
  }
}

template <typename Pred, typename Succ, typename InSig>
  requires valid_yield_upstream<Pred, InSig>
constexpr auto transfer_sig(const yield_node<Pred, Succ>& curr, InSig in_sig) {
  if constexpr (std::same_as<Pred, unbound>) {
    return in_sig;
  } else {
    return transfer_sig(curr.pred, in_sig);
  }
}

template <typename Pred, typename Succ>
consteval auto max_frontier(const yield_node<Pred, Succ>&) {
  return size_tag<max_frontier_v<Pred>>{};
}

} // namespace waveduct
