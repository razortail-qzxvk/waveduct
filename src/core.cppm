//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:core;
import std;

// Core type algebra and dual graph-construction hooks for waveduct:
// - Forward pass (`operator|` -> `chain`): assembles unbound SESE node descriptors
//   from upstream to downstream while preserving value categories.
// - Backward pass (`materialize`): binds each node to its downstream continuation
//   and optional wavefront host (`Ctx`), returning prvalues so immovable frames
//   reside directly at their final stack/static addresses via C++17 guaranteed
//   copy elision.

export namespace waveduct {

// Sentinel tag representing an unconnected upstream/downstream port or an absent host context.
struct unbound {};

// Three-tier contract violation trap (zero `<cstdlib>` / `std::abort()` dependency):
// 1. `consteval` evaluation calls non-constexpr `consteval_trap_triggered(reason)` so
//    compile-time proofs fail immediately with the exact `trap_reason` in diagnostics.
// 2. Runtime execution invokes mandatory board-level C hook `waveduct_trap_hook`
//    (left undefined by the library so firmware must explicitly handle safe shutdown),
//    followed by an optional atomic diagnostic callback (`set_trap_handler`), and
//    terminates unconditionally via hardware trap instruction (`__builtin_trap()`).
enum class trap_reason : std::uint8_t {
  frontier_overflow,
  frontier_bad_index,
  route_out_of_range,
};

using trap_handler_t = void (*)(trap_reason) noexcept;

extern "C" void waveduct_trap_hook(trap_reason reason) noexcept;

[[noreturn]] void consteval_trap_triggered(trap_reason reason) noexcept;

inline constinit std::atomic<trap_handler_t> active_trap_handler{nullptr};

inline trap_handler_t set_trap_handler(trap_handler_t fn) noexcept {
  return active_trap_handler.exchange(fn, std::memory_order_acq_rel);
}

[[nodiscard]] inline trap_handler_t get_trap_handler() noexcept {
  return active_trap_handler.load(std::memory_order_acquire);
}

[[noreturn]] inline void runtime_trap(trap_reason reason) noexcept {
  waveduct_trap_hook(reason);
  if (const auto fn = active_trap_handler.load(std::memory_order_acquire); fn != nullptr) {
    fn(reason);
  }
  __builtin_trap();
}

[[noreturn]] constexpr void trap(trap_reason reason) noexcept {
  if consteval {
    consteval_trap_triggered(reason);
  } else {
    runtime_trap(reason);
  }
}

// Type-level carrier for value/channel signatures `R(Args...)` (conventionally `void(Ts...)`).
template <typename Sig>
using sig = std::type_identity<Sig>;

template <typename T>
inline constexpr bool is_sig_v = false;
template <typename R, typename... Args>
inline constexpr bool is_sig_v<std::type_identity<R(Args...)>> = true;

template <std::size_t N>
using size_tag = std::integral_constant<std::size_t, N>;

// Unified slot payload adapter across `yield`, `when`, and `eval`:
// - Values and rvalues reside inline by move.
// - Lvalue references (`U&` / `const U&`) collapse to a single pointer (`U*`) for zero-copy passthrough.
template <typename Arg>
struct slot_arg_box {
  using stored_t = std::remove_cvref_t<Arg>;
  template <typename Src>
  static constexpr stored_t pack(Src&& src) { return std::forward<Src>(src); }
  static constexpr stored_t&& unpack(stored_t& s) noexcept { return std::move(s); }
};

template <typename U>
struct slot_arg_box<U&> {
  using stored_t = U*;
  static constexpr U* pack(U& ref) noexcept { return std::addressof(ref); }
  static constexpr U& unpack(U*& ptr) noexcept { return *ptr; }
};

// Identity frontier width for an open-ended entry port: a single active head of width 1.
consteval auto max_frontier(const unbound&) noexcept {
  return size_tag<1>{};
}

// Aggregate variadic product container (`product_box` / `product_type`).
// Unlike `std::tuple`, `product_box` remains a structural aggregate without user-declared
// constructors, allowing non-movable members (such as `when_frame` or `route_frame`) to be
// constructed in-place through C++17 guaranteed copy elision.
template <std::size_t I, typename T>
struct indexed_box {
  [[no_unique_address]] T value;
};

template <typename Seq, typename... Ts>
struct product_box;

template <std::size_t... Is, typename... Ts>
struct product_box<std::index_sequence<Is...>, Ts...> : indexed_box<Is, Ts>... {
  template <std::size_t I, typename T>
  constexpr T& get(this indexed_box<I, T>& self) noexcept {
    return self.value;
  }
  template <std::size_t I, typename T>
  constexpr const T& get(this const indexed_box<I, T>& self) noexcept {
    return self.value;
  }
  template <std::size_t I, typename T>
  constexpr T&& get(this indexed_box<I, T>&& self) noexcept {
    return std::move(self.value);
  }
  template <std::size_t I, typename T>
  constexpr const T&& get(this const indexed_box<I, T>&& self) noexcept {
    return std::move(self.value);
  }
};

template <>
struct product_box<std::index_sequence<>> {};

template <typename... Ts>
using product_type = product_box<std::index_sequence_for<Ts...>, Ts...>;

constexpr auto operator|(auto&& pred, auto&& curr)
  requires requires { chain(std::forward<decltype(pred)>(pred), std::forward<decltype(curr)>(curr)); }
{
  return chain(std::forward<decltype(pred)>(pred), std::forward<decltype(curr)>(curr));
}

constexpr auto materialize(auto&& curr, auto&& succ)
  requires requires { materialize(std::forward<decltype(curr)>(curr), std::forward<decltype(succ)>(succ), sig<void()>{}, unbound{}); }
{
  return materialize(std::forward<decltype(curr)>(curr), std::forward<decltype(succ)>(succ), sig<void()>{}, unbound{});
}

constexpr auto materialize(auto&& curr, auto&& succ, auto&& ctx)
  requires (!is_sig_v<std::remove_cvref_t<decltype(ctx)>>) &&
           requires { materialize(std::forward<decltype(curr)>(curr), std::forward<decltype(succ)>(succ), sig<void()>{}, std::forward<decltype(ctx)>(ctx)); }
{
  return materialize(std::forward<decltype(curr)>(curr), std::forward<decltype(succ)>(succ), sig<void()>{}, std::forward<decltype(ctx)>(ctx));
}

// Deduces the output signature produced by `Node` given an arrival signature `InSig` via ADL.
template <typename Node, typename InSig = sig<void()>>
using transfer_sig_t = typename decltype(transfer_sig(std::declval<const std::remove_cvref_t<Node>&>(), InSig{}))::type;

// Compile-time peak wavefront width `W_max` of a static graph
// (identity across `then`/`yield`, sum across `when` branches, maximum across `route` branches).
template <typename Node>
inline constexpr std::size_t max_frontier_v = decltype(max_frontier(std::declval<const std::remove_cvref_t<Node>&>()))::value;

} // namespace waveduct
