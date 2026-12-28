//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

#include <cstddef>
#include <cstdint>

namespace waveduct {

enum class TrapReason : std::uint8_t {
  RouteOutOfRange,
  AdmitBusyViolation,
  RegisterStateCorrupted,
  CertAlreadyBound,
  CertMovedFrom,
};

extern "C" void waveduct_trap_hook(TrapReason reason) noexcept;

inline constexpr std::size_t max_register_slot_bytes = 128;

namespace detail {

[[noreturn]] void consteval_trap_triggered(TrapReason reason) noexcept;

} // namespace detail

[[noreturn]] constexpr void trap(TrapReason reason) noexcept {
  if consteval {
    detail::consteval_trap_triggered(reason);
  } else {
    waveduct_trap_hook(reason);
    __builtin_trap();
  }
}

} // namespace waveduct
