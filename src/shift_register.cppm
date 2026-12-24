//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module shift_register;
import std;

// Standalone edge-triggered SPSC hardware shift-register substrate.
// - Zero graph or domain dependencies; fault handling is injected via `Trap`.
// - Three synchronization policies matched to physical execution topology:
//   1. `single_thread`: non-atomic loads/stores, 1-byte alignment (cooperative lanes).
//   2. `same_core`: `memory_order_relaxed` + compiler `atomic_signal_fence`
//      (zero hardware bus barriers for single-core ISR <-> thread preemption).
//   3. `cross_core`: `load(acquire)` / `store(release)` + 128-byte cache-line
//      isolation to prevent false sharing across asymmetric/symmetric cores.

export namespace shift_register {

inline constexpr std::size_t default_cap = 4;
inline constexpr std::size_t cacheline_bytes = 128;

[[noreturn]] void consteval_corrupted() noexcept;

struct default_trap {
  [[noreturn]] static constexpr void on_corrupted() noexcept {
    if consteval {
      consteval_corrupted();
    } else {
      __builtin_trap();
    }
  }
};

template <typename T>
concept valid_trap = requires {
  { T::on_corrupted() } noexcept;
};

template <valid_trap Trap>
[[noreturn]] constexpr void trigger_trap() noexcept {
  Trap::on_corrupted();
  if consteval {
    consteval_corrupted();
  } else {
    __builtin_trap();
  }
}

struct single_thread {
  static constexpr std::size_t line_align = 1;
  template <typename T>
  static constexpr std::size_t atomic_align = alignof(T);

  template <typename T>
  [[nodiscard]] static constexpr T load_relaxed(T& obj) noexcept {
    return obj;
  }
  template <typename T>
  [[nodiscard]] static constexpr T load_acquire(T& obj) noexcept {
    return obj;
  }
  template <typename T>
  static constexpr void store_release(T& obj, std::type_identity_t<T> desired) noexcept {
    obj = desired;
  }
  template <typename T>
  [[nodiscard]] static constexpr T exchange_acq_rel(T& obj, std::type_identity_t<T> desired) noexcept {
    return std::exchange(obj, desired);
  }
};

struct same_core {
  static constexpr std::size_t line_align = 1;
  template <typename T>
  static constexpr std::size_t atomic_align = std::atomic_ref<T>::required_alignment;

  template <typename T>
  [[nodiscard]] static constexpr T load_relaxed(T& obj) noexcept {
    if consteval {
      return obj;
    } else {
      return std::atomic_ref<T>(obj).load(std::memory_order_relaxed);
    }
  }
  template <typename T>
  [[nodiscard]] static constexpr T load_acquire(T& obj) noexcept {
    if consteval {
      return obj;
    } else {
      const T val = std::atomic_ref<T>(obj).load(std::memory_order_relaxed);
      std::atomic_signal_fence(std::memory_order_acquire);
      return val;
    }
  }
  template <typename T>
  static constexpr void store_release(T& obj, std::type_identity_t<T> desired) noexcept {
    if consteval {
      obj = desired;
    } else {
      std::atomic_signal_fence(std::memory_order_release);
      std::atomic_ref<T>(obj).store(desired, std::memory_order_relaxed);
    }
  }
  template <typename T>
  [[nodiscard]] static constexpr T exchange_acq_rel(T& obj, std::type_identity_t<T> desired) noexcept {
    if consteval {
      return std::exchange(obj, desired);
    } else {
      std::atomic_signal_fence(std::memory_order_release);
      const T prev = std::atomic_ref<T>(obj).exchange(desired, std::memory_order_relaxed);
      std::atomic_signal_fence(std::memory_order_acquire);
      return prev;
    }
  }
};

struct cross_core {
  static constexpr std::size_t line_align = cacheline_bytes;
  template <typename T>
  static constexpr std::size_t atomic_align = std::atomic_ref<T>::required_alignment;

  template <typename T>
  [[nodiscard]] static constexpr T load_relaxed(T& obj) noexcept {
    if consteval {
      return obj;
    } else {
      return std::atomic_ref<T>(obj).load(std::memory_order_relaxed);
    }
  }
  template <typename T>
  [[nodiscard]] static constexpr T load_acquire(T& obj) noexcept {
    if consteval {
      return obj;
    } else {
      return std::atomic_ref<T>(obj).load(std::memory_order_acquire);
    }
  }
  template <typename T>
  static constexpr void store_release(T& obj, std::type_identity_t<T> desired) noexcept {
    if consteval {
      obj = desired;
    } else {
      std::atomic_ref<T>(obj).store(desired, std::memory_order_release);
    }
  }
  template <typename T>
  [[nodiscard]] static constexpr T exchange_acq_rel(T& obj, std::type_identity_t<T> desired) noexcept {
    if consteval {
      return std::exchange(obj, desired);
    } else {
      return std::atomic_ref<T>(obj).exchange(desired, std::memory_order_acq_rel);
    }
  }
};

template <typename P>
concept valid_policy = std::same_as<P, single_thread> || std::same_as<P, same_core> || std::same_as<P, cross_core>;

template <typename S>
concept valid_slot =
    std::default_initializable<S> &&
    std::is_trivially_destructible_v<S> &&
    requires(S& s) {
      { s.take() } noexcept;
    } && (!std::is_void_v<decltype(std::declval<S&>().take())>);

// Discriminator-free union cell for trivially destructible value tuples.
template <typename... Ts>
  requires(std::is_trivially_destructible_v<Ts> && ...) && ((!std::is_reference_v<Ts>) && ...)
struct slot {
  using value_type = std::tuple<Ts...>;
  union storage_t {
    char _{};
    value_type data;
  } storage{};

  template <typename... Args>
  constexpr void park(Args&&... args) {
    std::construct_at(std::addressof(storage.data), std::forward<Args>(args)...);
  }
  [[nodiscard]] constexpr value_type take() noexcept {
    return std::move(storage.data);
  }
};

template <>
struct slot<> {
  using value_type = std::tuple<>;
  constexpr void park() noexcept {}
  [[nodiscard]] constexpr value_type take() noexcept { return {}; }
};

template <std::size_t Cap>
using cursor_t = std::conditional_t<(Cap <= 127), std::uint8_t, std::conditional_t<(Cap <= 32767), std::uint16_t, std::size_t>>;

// Bounded SPSC FIFO latch:
// - Primary template (`Cap >= 2`): `[0, 2 * Cap)` mirrored-cursor ring without modulo division.
// - Partial specialization (`Cap == 1`): 1-byte full/empty flip-flop + single inline slot.
template <valid_slot Slot, valid_policy Policy = cross_core, std::size_t Cap = default_cap, valid_trap Trap = default_trap>
  requires(Cap >= 1)
struct alignas(std::max({alignof(Slot), Policy::template atomic_align<cursor_t<Cap>>, Policy::line_align})) latch {
  constexpr latch() = default;
  latch(const latch&) = delete;
  latch(latch&&) = delete;
  latch& operator=(const latch&) = delete;
  latch& operator=(latch&&) = delete;

  using slot_type = Slot;
  using policy_type = Policy;
  using trap_type = Trap;
  using value_type = decltype(std::declval<Slot&>().take());
  using cursor_type = cursor_t<Cap>;

  static constexpr std::size_t capacity = Cap;
  static constexpr std::size_t slot_bytes = std::is_empty_v<Slot> ? 0uz : sizeof(Slot);
  static constexpr std::size_t payload_bytes = Cap * slot_bytes;
  static constexpr std::size_t cursor_align = std::max(Policy::template atomic_align<cursor_type>, Policy::line_align);
  static constexpr std::size_t slot_align = std::max(alignof(Slot), Policy::line_align);

  static consteval std::size_t total_bytes() noexcept { return sizeof(latch); }
  static consteval std::size_t overhead_bytes() noexcept { return sizeof(latch) - payload_bytes; }

  static constexpr cursor_type next(cursor_type pos) noexcept {
    const auto p = static_cast<std::size_t>(pos) + 1uz;
    return static_cast<cursor_type>((p == 2uz * Cap) ? 0uz : p);
  }
  static constexpr std::size_t index(cursor_type pos) noexcept {
    const auto p = static_cast<std::size_t>(pos);
    return (p >= Cap) ? (p - Cap) : p;
  }
  static constexpr bool is_full(cursor_type w, cursor_type r) noexcept {
    const auto wz = static_cast<std::size_t>(w);
    const auto rz = static_cast<std::size_t>(r);
    return (wz == rz + Cap) || (rz == wz + Cap);
  }

  alignas(cursor_align) cursor_type write_pos{0};
  alignas(cursor_align) cursor_type read_pos{0};
  alignas(slot_align) [[no_unique_address]] std::array<Slot, Cap> slots{};

  [[nodiscard]] constexpr bool can_push() noexcept {
    const auto w = Policy::load_relaxed(write_pos);
    const auto r = Policy::load_relaxed(read_pos);
    return !is_full(w, r);
  }

  [[nodiscard]] constexpr bool is_valid() noexcept {
    const auto w = Policy::load_relaxed(write_pos);
    const auto r = Policy::load_relaxed(read_pos);
    return w != r;
  }

  template <typename... Args>
  constexpr void push_slot(Args&&... args) {
    const auto w = Policy::load_relaxed(write_pos);
    const auto r = Policy::load_acquire(read_pos);
    if (is_full(w, r)) [[unlikely]] {
      trigger_trap<Trap>();
    }
    slots[index(w)].park(std::forward<Args>(args)...);
    Policy::store_release(write_pos, next(w));
  }

  [[nodiscard]] constexpr value_type pop_slot() noexcept {
    const auto w = Policy::load_acquire(write_pos);
    const auto r = Policy::load_relaxed(read_pos);
    if (w == r) [[unlikely]] {
      trigger_trap<Trap>();
    }
    auto taken = slots[index(r)].take();
    Policy::store_release(read_pos, next(r));
    return taken;
  }
};

template <valid_slot Slot, valid_policy Policy, valid_trap Trap>
struct alignas(std::max({alignof(Slot), Policy::template atomic_align<std::uint8_t>, Policy::line_align})) latch<Slot, Policy, 1, Trap> {
  constexpr latch() = default;
  latch(const latch&) = delete;
  latch(latch&&) = delete;
  latch& operator=(const latch&) = delete;
  latch& operator=(latch&&) = delete;

  using slot_type = Slot;
  using policy_type = Policy;
  using trap_type = Trap;
  using value_type = decltype(std::declval<Slot&>().take());

  static constexpr std::size_t capacity = 1;
  static constexpr std::size_t slot_bytes = std::is_empty_v<Slot> ? 0uz : sizeof(Slot);
  static constexpr std::size_t payload_bytes = slot_bytes;

  static consteval std::size_t total_bytes() noexcept { return sizeof(latch); }
  static consteval std::size_t overhead_bytes() noexcept { return sizeof(latch) - payload_bytes; }

  alignas(Policy::template atomic_align<std::uint8_t>) std::uint8_t full{0};
  [[no_unique_address]] Slot cell{};

  [[nodiscard]] constexpr bool can_push() noexcept {
    return Policy::load_relaxed(full) == 0;
  }

  [[nodiscard]] constexpr bool is_valid() noexcept {
    return Policy::load_relaxed(full) != 0;
  }

  template <typename... Args>
  constexpr void push_slot(Args&&... args) {
    if (Policy::load_acquire(full) != 0) [[unlikely]] {
      trigger_trap<Trap>();
    }
    cell.park(std::forward<Args>(args)...);
    Policy::store_release(full, std::uint8_t{1});
  }

  [[nodiscard]] constexpr value_type pop_slot() noexcept {
    if (Policy::load_acquire(full) == 0) [[unlikely]] {
      trigger_trap<Trap>();
    }
    auto taken = cell.take();
    Policy::store_release(full, std::uint8_t{0});
    return taken;
  }
};

} // namespace shift_register

export template <shift_register::valid_slot Slot,
                 shift_register::valid_policy Policy = shift_register::cross_core,
                 std::size_t Cap = shift_register::default_cap,
                 shift_register::valid_trap Trap = shift_register::default_trap>
struct ShiftRegister : shift_register::latch<Slot, Policy, Cap, Trap> {};
