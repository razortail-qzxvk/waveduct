//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:to;
export import :when;
export import shift_register;
export import triple_buffer;
import std;

// Domain-crossing and micro-stepping cut node (`to` and `yield`):
// - `to<Dest, Cap>()` / `to<Dest, ShiftRegister>()`: bounded FIFO register with strict
//   backpressure (Kahn deterministic transport); evaporates to 0 bytes if `Src == Dest`.
// - `to<Dest, TripleBuffer>()`: wait-free O(1) latest-overwrite mailbox breaking upstream
//   backpressure for fast-producer -> slow-consumer sampling; evaporates if `Src == Dest`.
// - `yield()`: intra-domain 1-slot `single_thread` cut (`evaporate_same_domain = false`),
//   enabling zero-atomic cooperative micro-stepping within a single domain/lane.
// - Rejects bare mutable lvalue references (`T&`), non-trivially-destructible payloads,
//   and value packs exceeding `max_register_slot_bytes`.

namespace waveduct {

template <std::size_t Cap = shift_register::default_cap>
  requires(Cap >= 1)
struct ShiftRegisterSpec {
  static constexpr bool evaporate_same_domain = true;
  static constexpr bool notify_dest_on_push = true;
  static constexpr bool notify_source_on_pop = true;
  template <shift_register::valid_slot Slot, shift_register::valid_policy Policy, shift_register::valid_trap Trap>
  using Register = ShiftRegister<Slot, Policy, Cap, Trap>;
};

struct TripleBufferSpec {
  static constexpr bool evaporate_same_domain = true;
  static constexpr bool notify_dest_on_push = true;
  static constexpr bool notify_source_on_pop = false;
  template <shift_register::valid_slot Slot, shift_register::valid_policy Policy, shift_register::valid_trap Trap>
  using Register = TripleBuffer<Slot, Policy, Trap>;
};

struct YieldSpec {
  static constexpr bool evaporate_same_domain = false;
  static constexpr bool notify_dest_on_push = false;
  static constexpr bool notify_source_on_pop = false;
  template <shift_register::valid_slot Slot, shift_register::valid_policy Policy, shift_register::valid_trap Trap>
  using Register = ShiftRegister<Slot, Policy, 1, Trap>;
};

template <typename T>
constexpr bool is_to_spec_v = false;
template <std::size_t Cap>
constexpr bool is_to_spec_v<ShiftRegisterSpec<Cap>> = true;
template <>
constexpr bool is_to_spec_v<TripleBufferSpec> = true;
template <>
constexpr bool is_to_spec_v<YieldSpec> = true;

template <typename T>
concept ValidToSpec = is_to_spec_v<T>;

template <typename T>
concept ValidToTarget = ValidDomain<T> || std::same_as<T, Unbound>;

template <ValidToTarget Target, ValidDomain SrcDomain>
using ResolveToDest = std::conditional_t<std::same_as<Target, Unbound>, SrcDomain, Target>;

template <ValidToTarget Target, ValidToSpec Spec, ValidDomain SrcDomain>
inline constexpr bool is_evaporated_to_v =
    Spec::evaporate_same_domain && std::same_as<SrcDomain, ResolveToDest<Target, SrcDomain>>;

template <ValidToTarget Target, ValidToSpec Spec = ShiftRegisterSpec<>, typename Pred = Unbound>
struct ToNode {
  [[no_unique_address]] Pred pred{};
};
export template <ValidDomain DestDomain, std::size_t Cap = shift_register::default_cap>
  requires(Cap >= 1)
constexpr auto to() noexcept {
  return ToNode<DestDomain, ShiftRegisterSpec<Cap>>{};
}
export template <ValidDomain DestDomain, std::size_t Cap = shift_register::default_cap, typename Pred>
  requires(Cap >= 1)
constexpr auto to(Pred pred) {
  return pred | to<DestDomain, Cap>();
}
export template <ValidDomain DestDomain,
                 template <shift_register::valid_slot, shift_register::valid_policy, shift_register::valid_trap> class Reg>
  requires std::same_as<Reg<shift_register::slot<>, shift_register::single_thread, shift_register::default_trap>,
                        TripleBuffer<shift_register::slot<>, shift_register::single_thread, shift_register::default_trap>>
constexpr auto to() noexcept {
  return ToNode<DestDomain, TripleBufferSpec>{};
}
export template <ValidDomain DestDomain,
                 template <shift_register::valid_slot, shift_register::valid_policy, shift_register::valid_trap> class Reg,
                 typename Pred>
  requires std::same_as<Reg<shift_register::slot<>, shift_register::single_thread, shift_register::default_trap>,
                        TripleBuffer<shift_register::slot<>, shift_register::single_thread, shift_register::default_trap>>
constexpr auto to(Pred pred) {
  return pred | to<DestDomain, Reg>();
}
export template <ValidDomain DestDomain,
                 template <shift_register::valid_slot, shift_register::valid_policy, std::size_t, shift_register::valid_trap> class Reg>
  requires std::same_as<Reg<shift_register::slot<>, shift_register::single_thread, shift_register::default_cap, shift_register::default_trap>,
                        ShiftRegister<shift_register::slot<>, shift_register::single_thread, shift_register::default_cap, shift_register::default_trap>>
constexpr auto to() noexcept {
  return ToNode<DestDomain, ShiftRegisterSpec<>>{};
}
export template <ValidDomain DestDomain,
                 template <shift_register::valid_slot, shift_register::valid_policy, std::size_t, shift_register::valid_trap> class Reg,
                 typename Pred>
  requires std::same_as<Reg<shift_register::slot<>, shift_register::single_thread, shift_register::default_cap, shift_register::default_trap>,
                        ShiftRegister<shift_register::slot<>, shift_register::single_thread, shift_register::default_cap, shift_register::default_trap>>
constexpr auto to(Pred pred) {
  return pred | to<DestDomain, Reg>();
}
export constexpr auto yield() noexcept {
  return ToNode<Unbound, YieldSpec>{};
}
export template <typename Pred>
constexpr auto yield(Pred pred) {
  return pred | yield();
}
export template <ValidToTarget Target, ValidToSpec Spec, typename OldPred, typename NewPred>
constexpr auto chain(ToNode<Target, Spec, OldPred> curr, NewPred pred) {
  auto next_pred = left_associate(curr.pred, pred);
  return ToNode<Target, Spec, decltype(next_pred)>{next_pred};
}

template <typename Arg>
constexpr bool is_mutable_lref_v = std::is_lvalue_reference_v<Arg> && !std::is_const_v<std::remove_reference_t<Arg>>;
template <typename Arg>
concept ValidRegisterArg =
    (!is_mutable_lref_v<Arg>) &&
    std::is_trivially_destructible_v<std::remove_cvref_t<Arg>> &&
    std::constructible_from<std::remove_cvref_t<Arg>, Arg> &&
    std::move_constructible<std::remove_cvref_t<Arg>>;
template <typename... Args>
concept ValidRegisterPayload =
    (ValidRegisterArg<Args> && ...) &&
    ((sizeof(std::remove_cvref_t<Args>) + ... + 0uz) <= max_register_slot_bytes);

template <ValidToTarget Target, ValidToSpec Spec, typename SrcDomain, typename... Args>
  requires(is_evaporated_to_v<Target, Spec, SrcDomain> || ValidRegisterPayload<Args...>)
constexpr auto to_duct(std::type_identity<SrcDomain(Args...)>) {
  using DestDomain = ResolveToDest<Target, SrcDomain>;
  if constexpr (is_evaporated_to_v<Target, Spec, SrcDomain>) {
    return std::type_identity<DestDomain(Args...)>{};
  } else {
    return std::type_identity<DestDomain(std::remove_cvref_t<Args>...)>{};
  }
}
export template <ValidToTarget Target, ValidToSpec Spec, typename Pred, ValidDuct PreprocessInDuct>
  requires requires(const Pred& p, PreprocessInDuct d) { to_duct<Target, Spec>(pred_duct(p, d)); }
constexpr auto couple_duct(const ToNode<Target, Spec, Pred>& curr, PreprocessInDuct preprocess_in_duct) {
  return to_duct<Target, Spec>(pred_duct(curr.pred, preprocess_in_duct));
}

export template <ValidToTarget Target, ValidToSpec Spec, typename Pred, ValidDuct PreprocessInDuct>
consteval bool has_cut(std::type_identity<ToNode<Target, Spec, Pred>>, PreprocessInDuct preprocess_in_duct) noexcept {
  using InDuct = PredDuct<Pred, PreprocessInDuct>;
  return pred_has_cut(std::type_identity<Pred>{}, preprocess_in_duct) || !is_evaporated_to_v<Target, Spec, DuctDomain<InDuct>>;
}

// Deduces the minimal memory-order and cache-line policy from source/destination topology.
template <ValidDomain Src, ValidDomain Dst>
using DeducedPolicy = std::conditional_t<
    Src::desc.core != Dst::desc.core,
    shift_register::cross_core,
    std::conditional_t<Src::desc.thread != Dst::desc.thread,
                       shift_register::same_core,
                       shift_register::single_thread>>;

struct ToTrap {
  [[noreturn]] static constexpr void on_corrupted() noexcept {
    trap(TrapReason::RegisterStateCorrupted);
  }
};
template <ValidDuct InDuct, ValidDomain Dest, ValidToSpec Spec, typename Succ>
struct ToFrame : Spec::template Register<DuctSlot<decltype(to_duct<Dest, Spec>(InDuct{}))>,
                                         DeducedPolicy<DuctDomain<InDuct>, Dest>,
                                         ToTrap> {
  using SrcDomain = DuctDomain<InDuct>;
  using DestDomain = Dest;
  using SpecType = Spec;
  using OutDuct = decltype(to_duct<DestDomain, Spec>(InDuct{}));
  using Policy = DeducedPolicy<SrcDomain, DestDomain>;

  alignas(std::max(alignof(Succ), Policy::line_align)) [[no_unique_address]] Succ downstream;

  template <typename MakeSucc>
  constexpr explicit ToFrame(MakeSucc make_succ) : downstream(make_succ()) {}
};

export template <ValidToTarget Target, ValidToSpec Spec, typename MakeSucc, ValidDuct InDuct>
constexpr auto materialize(ToNode<Target, Spec, Unbound>, MakeSucc make_succ, InDuct) {
  using SrcDomain = DuctDomain<InDuct>;
  using DestDomain = ResolveToDest<Target, SrcDomain>;
  if constexpr (is_evaporated_to_v<Target, Spec, SrcDomain>) {
    return make_succ();
  } else {
    return ToFrame<InDuct, DestDomain, Spec, decltype(make_succ())>(make_succ);
  }
}
export template <ValidToTarget Target, ValidToSpec Spec, typename Pred, typename MakeSucc, ValidDuct PreprocessInDuct>
constexpr auto materialize(ToNode<Target, Spec, Pred> curr, MakeSucc make_succ, PreprocessInDuct preprocess_in_duct) {
  using InDuct = PredDuct<Pred, PreprocessInDuct>;
  using SrcDomain = DuctDomain<InDuct>;
  using DestDomain = ResolveToDest<Target, SrcDomain>;
  if constexpr (is_evaporated_to_v<Target, Spec, SrcDomain>) {
    return materialize(curr.pred, make_succ, preprocess_in_duct);
  } else {
    return materialize(curr.pred, [make_succ] { return ToFrame<InDuct, DestDomain, Spec, decltype(make_succ())>(make_succ); }, preprocess_in_duct);
  }
}

export template <ValidDuct InDuct, ValidDomain DestDomain, ValidToSpec Spec, typename Succ, typename... Args>
constexpr void push(ToFrame<InDuct, DestDomain, Spec, Succ>& frame, Args&&... args) {
  using Frame = ToFrame<InDuct, DestDomain, Spec, Succ>;
  frame.push_slot(std::forward<Args>(args)...);
  // Suppress redundant external OS doorbell notifications across intra-thread lane transitions.
  if constexpr (Spec::notify_dest_on_push && !std::same_as<typename Frame::Policy, shift_register::single_thread>) {
    if !consteval {
      if constexpr (DestDomain::desc.notify != nullptr) {
        DestDomain::desc.notify();
      }
    }
  }
}

template <ValidDuct InDuct, ValidDomain DestDomain, ValidToSpec Spec, typename Succ>
constexpr void push_to_downstream(ToFrame<InDuct, DestDomain, Spec, Succ>& frame) {
  using Frame = ToFrame<InDuct, DestDomain, Spec, Succ>;
  auto taken = frame.pop_slot();
  if constexpr (Spec::notify_source_on_pop && !std::same_as<typename Frame::Policy, shift_register::single_thread>) {
    if !consteval {
      if constexpr (Frame::SrcDomain::desc.notify != nullptr) {
        Frame::SrcDomain::desc.notify();
      }
    }
  }
  DuctSlot<typename Frame::OutDuct>::push_taken(frame.downstream, taken);
}

} // namespace waveduct
