//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

// Primary freestanding C++23 header-only entry point for waveduct (GCC 14.3+ / Clang 19+).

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
