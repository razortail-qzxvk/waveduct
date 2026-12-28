//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

// Primary C++23 header-only entry point for waveduct (GCC 14.3+ / Clang 19+).
// For Zephyr RTOS lower-half host primitives (`SemDoorbell`, `SpinSharedEntry`,
// `StaticEntryRef`, `HostedBoard`), include `<waveduct/zephyr_host.hpp>`.

#include "cooldown_arbiter.hpp"
#include "shift_register.hpp"
#include "triple_buffer.hpp"

#include "detail/extra.hpp"
#include "detail/then.hpp"
#include "detail/route.hpp"
#include "detail/when.hpp"
#include "detail/to.hpp"
#include "detail/eval.hpp"
#include "detail/super.hpp"
