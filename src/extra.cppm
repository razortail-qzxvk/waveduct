//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:extra;
import std;

namespace waveduct {

export enum class TrapReason : std::uint8_t {
  RouteOutOfRange,
  AdmitBusyViolation,
  RegisterStateCorrupted,
  CertAlreadyBound,
  CertMovedFrom,
};

// Mandatory board-level fault hook: intentionally left undefined by waveduct so
// firmware and host binaries must explicitly handle contract violations at link time.
extern "C" void waveduct_trap_hook(TrapReason reason) noexcept;

// Non-constexpr sentinel: surfaces the exact `TrapReason` in compiler diagnostics
// if a contract violation occurs during `consteval` formal verification.
[[noreturn]] void consteval_trap_triggered(TrapReason reason) noexcept;

export [[noreturn]] constexpr void trap(TrapReason reason) noexcept {
  if consteval {
    consteval_trap_triggered(reason);
  } else {
    waveduct_trap_hook(reason);
    __builtin_trap();
  }
}

// Compile-time per-slot value payload budget across `to` / `yield` registers.
// Larger immovable buffers should stay in static storage and pass explicit pointers.
export inline constexpr std::size_t max_register_slot_bytes = 128;

} // namespace waveduct
