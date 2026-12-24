//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module triple_buffer;
export import shift_register;
import std;

// Standalone wait-free O(1) SPSC latest-overwrite triple buffer.
// - Reuses `shift_register` memory-order policies, slot concept, and trap contract.
// - Producer never blocks (`can_push()` is unconditionally true): each push swaps
//   the newly written cell with the shared middle index and sets `fresh_bit`,
//   discarding any unconsumed older snapshot.
// - Consumer atomically swaps its read index with the shared middle index and clears
//   `fresh_bit`, observing a tear-free snapshot of the most recent publication.
// - Under `cross_core`, all three control indices and all three payload cells occupy
//   distinct 128-byte cache lines.

export namespace triple_buffer {

template <typename Slot, std::size_t Align>
struct alignas(Align) aligned_cell {
  [[no_unique_address]] Slot slot{};
};

template <shift_register::valid_slot Slot,
          shift_register::valid_policy Policy = shift_register::cross_core,
          shift_register::valid_trap Trap = shift_register::default_trap>
struct alignas(std::max({alignof(Slot), Policy::template atomic_align<std::uint8_t>, Policy::line_align})) buffer {
  constexpr buffer() = default;
  buffer(const buffer&) = delete;
  buffer(buffer&&) = delete;
  buffer& operator=(const buffer&) = delete;
  buffer& operator=(buffer&&) = delete;

  using slot_type = Slot;
  using policy_type = Policy;
  using trap_type = Trap;
  using value_type = decltype(std::declval<Slot&>().take());

  static constexpr std::size_t capacity = 3;
  static constexpr std::size_t slot_bytes = std::is_empty_v<Slot> ? 0uz : sizeof(Slot);
  static constexpr std::size_t payload_bytes = capacity * slot_bytes;
  static constexpr std::size_t ctrl_align = std::max(Policy::template atomic_align<std::uint8_t>, Policy::line_align);
  static constexpr std::size_t slot_align = std::max(alignof(Slot), Policy::line_align);

  using cell_type = aligned_cell<Slot, slot_align>;

  static consteval std::size_t total_bytes() noexcept { return sizeof(buffer); }
  static consteval std::size_t overhead_bytes() noexcept { return sizeof(buffer) - payload_bytes; }

  static constexpr std::uint8_t fresh_bit = 0x01U;
  static constexpr std::uint8_t initial_shared = static_cast<std::uint8_t>(1U << 1U);

  alignas(ctrl_align) std::uint8_t write_idx{0};
  alignas(ctrl_align) std::uint8_t shared{initial_shared};
  alignas(ctrl_align) std::uint8_t read_idx{2};
  alignas(slot_align) [[no_unique_address]] std::array<cell_type, capacity> cells{};

  [[nodiscard]] constexpr bool can_push() const noexcept {
    return true;
  }

  [[nodiscard]] constexpr bool is_valid() noexcept {
    return (Policy::load_relaxed(shared) & fresh_bit) != 0U;
  }

  template <typename... Args>
  constexpr void push_slot(Args&&... args) {
    const auto w = write_idx;
    if (w >= capacity) [[unlikely]] {
      shift_register::trigger_trap<Trap>();
    }
    cells[w].slot.park(std::forward<Args>(args)...);
    const auto desired = static_cast<std::uint8_t>((w << 1U) | fresh_bit);
    const auto prev = Policy::exchange_acq_rel(shared, desired);
    const auto next_w = static_cast<std::uint8_t>(prev >> 1U);
    if (next_w >= capacity) [[unlikely]] {
      shift_register::trigger_trap<Trap>();
    }
    write_idx = next_w;
  }

  [[nodiscard]] constexpr value_type pop_slot() noexcept {
    const auto r = read_idx;
    if (r >= capacity) [[unlikely]] {
      shift_register::trigger_trap<Trap>();
    }
    const auto desired = static_cast<std::uint8_t>(r << 1U);
    const auto prev = Policy::exchange_acq_rel(shared, desired);
    const auto next_r = static_cast<std::uint8_t>(prev >> 1U);
    if ((prev & fresh_bit) == 0U || next_r >= capacity) [[unlikely]] {
      shift_register::trigger_trap<Trap>();
    }
    read_idx = next_r;
    return cells[next_r].slot.take();
  }
};

} // namespace triple_buffer

export template <shift_register::valid_slot Slot,
                 shift_register::valid_policy Policy = shift_register::cross_core,
                 shift_register::valid_trap Trap = shift_register::default_trap>
struct TripleBuffer : triple_buffer::buffer<Slot, Policy, Trap> {};
