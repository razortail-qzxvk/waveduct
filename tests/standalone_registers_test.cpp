//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

// Verifies that `shift_register` and `triple_buffer` can be imported and linked
// completely standalone without importing `waveduct` or defining `waveduct_trap_hook`.

import std;
import shift_register;
import triple_buffer;

namespace {

constexpr bool test_standalone_shift_register() {
  using namespace shift_register;

  struct move_only_word {
    int v;
    constexpr explicit move_only_word(int x) noexcept : v(x) {}
    move_only_word(const move_only_word&) = delete;
    constexpr move_only_word(move_only_word&&) noexcept = default;
  };

  using local_1_t = ShiftRegister<slot<int>, single_thread, 1>;
  using local_4_t = ShiftRegister<slot<int>, same_core>;
  using pulse_1_t = ShiftRegister<slot<>, same_core, 1>;
  using cross_1_t = ShiftRegister<slot<int>, cross_core, 1>;
  using cross_4_t = ShiftRegister<slot<int>, cross_core>;

  static_assert(!std::is_copy_constructible_v<local_4_t> && !std::is_move_constructible_v<local_4_t>);
  static_assert(local_4_t::capacity == 4 && cross_4_t::capacity == 4);
  static_assert(local_1_t::total_bytes() == 8 && local_1_t::overhead_bytes() == 4);
  static_assert(local_4_t::total_bytes() == 20 && local_4_t::payload_bytes == 16 && local_4_t::overhead_bytes() == 4);
  static_assert(pulse_1_t::total_bytes() == 1 && pulse_1_t::payload_bytes == 0 && pulse_1_t::overhead_bytes() == 1);
  static_assert(cross_1_t::total_bytes() == 128 && cross_1_t::payload_bytes == 4 && cross_1_t::overhead_bytes() == 124);
  static_assert(cross_4_t::total_bytes() == 384 && cross_4_t::payload_bytes == 16 && cross_4_t::overhead_bytes() == 368);

  ShiftRegister<slot<move_only_word>, same_core> reg{};
  reg.push_slot(move_only_word{1});
  reg.push_slot(move_only_word{2});
  reg.push_slot(move_only_word{3});
  reg.push_slot(move_only_word{4});
  if (reg.can_push()) return false;

  int acc = 0;
  acc += std::get<0>(reg.pop_slot()).v;
  acc += std::get<0>(reg.pop_slot()).v;
  reg.push_slot(move_only_word{10});
  reg.push_slot(move_only_word{22});
  if (reg.can_push()) return false;

  while (reg.is_valid()) {
    acc += std::get<0>(reg.pop_slot()).v;
  }
  return acc == 42 && reg.can_push();
}

constexpr bool test_standalone_triple_buffer() {
  struct move_only_word {
    int v;
    constexpr explicit move_only_word(int x) noexcept : v(x) {}
    move_only_word(const move_only_word&) = delete;
    constexpr move_only_word(move_only_word&&) noexcept = default;
  };

  using local_t = TripleBuffer<shift_register::slot<int>, shift_register::single_thread>;
  using same_t = TripleBuffer<shift_register::slot<int>, shift_register::same_core>;
  using pulse_t = TripleBuffer<shift_register::slot<>, shift_register::same_core>;
  using cross_t = TripleBuffer<shift_register::slot<int>, shift_register::cross_core>;

  static_assert(!std::is_copy_constructible_v<same_t> && !std::is_move_constructible_v<same_t>);
  static_assert(local_t::capacity == 3 && same_t::capacity == 3 && cross_t::capacity == 3);
  static_assert(local_t::total_bytes() == 16 && local_t::payload_bytes == 12 && local_t::overhead_bytes() == 4);
  static_assert(same_t::total_bytes() == 16 && same_t::payload_bytes == 12 && same_t::overhead_bytes() == 4);
  static_assert(pulse_t::total_bytes() == 6 && pulse_t::payload_bytes == 0 && pulse_t::overhead_bytes() == 6);
  static_assert(cross_t::total_bytes() == 768 && cross_t::payload_bytes == 12 && cross_t::overhead_bytes() == 756);

  TripleBuffer<shift_register::slot<move_only_word>, shift_register::same_core> tb{};
  if (tb.is_valid() || !tb.can_push()) return false;

  for (int i = 1; i <= 10; ++i) {
    if (!tb.can_push()) return false;
    tb.push_slot(move_only_word{i * 2});
  }
  if (!tb.is_valid()) return false;

  int acc = std::get<0>(tb.pop_slot()).v; // 20
  if (tb.is_valid()) return false;

  tb.push_slot(move_only_word{7});
  tb.push_slot(move_only_word{22});
  acc += std::get<0>(tb.pop_slot()).v; // 20 + 22 = 42
  if (tb.is_valid() || !tb.can_push()) return false;

  pulse_t pulse{};
  if (pulse.is_valid()) return false;
  pulse.push_slot();
  pulse.push_slot();
  if (!pulse.is_valid()) return false;
  [[maybe_unused]] auto empty_val = pulse.pop_slot();
  return acc == 42 && !pulse.is_valid();
}

static_assert(test_standalone_shift_register());
static_assert(test_standalone_triple_buffer());

} // namespace

int main() {
  return (test_standalone_shift_register() && test_standalone_triple_buffer()) ? 0 : 1;
}
