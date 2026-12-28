//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>

#include "waveduct.hpp"

// Super-dimension lower-half host adapters for Zephyr RTOS (`waveduct::zephyr`):
// - `SemDoorbell` + `WAVEDUCT_ZEPHYR_DOORBELL_DEFINE`: ISR-safe binary `k_sem` doorbell.
// - `SpinSharedEntry<Cert>`: `k_spinlock`-guarded MPSC entry safe across ISRs & SMP cores.
// - `StaticEntryRef<Args...>`: zero-heap `constinit` trampoline handle erasing `Board::RootType`.
// - `HostedBoard<BoardType>`: optional single-issuance runtime lock wrapper.
// - `run_worker_loop(bell, driver)`: drain-then-pend loop for `RWHeadCert` / `RWHead`.

namespace waveduct::zephyr {

class SemDoorbell {
  struct k_sem* sem;
  std::atomic<std::size_t> rings{0};
  std::atomic<bool> stopped{false};

public:
  constexpr explicit SemDoorbell(struct k_sem& backing_sem) noexcept : sem(std::addressof(backing_sem)) {}

  SemDoorbell(const SemDoorbell&) = delete;
  SemDoorbell& operator=(const SemDoorbell&) = delete;

  void notify() noexcept {
    rings.fetch_add(1u, std::memory_order_release);
    k_sem_give(sem);
  }

  template <typename ReadyPred>
  [[nodiscard]] bool wait(ReadyPred&& is_ready, k_timeout_t timeout = K_FOREVER) {
    if (is_ready()) {
      return true;
    }
    if (stopped.load(std::memory_order_acquire)) {
      return is_ready();
    }
    (void)k_sem_take(sem, timeout);
    return !stopped.load(std::memory_order_acquire) || is_ready();
  }

  void request_stop() noexcept {
    stopped.store(true, std::memory_order_release);
    k_sem_give(sem);
  }

  void reset() noexcept {
    k_sem_reset(sem);
    stopped.store(false, std::memory_order_release);
    rings.store(0u, std::memory_order_release);
  }

  [[nodiscard]] std::size_t ring_count() const noexcept {
    return rings.load(std::memory_order_acquire);
  }
};

template <SemDoorbell& Bell>
void ring_doorbell() noexcept {
  Bell.notify();
}

template <typename BoardType>
class HostedBoard {
  BoardType board;
  bool wired{false};

public:
  HostedBoard(const HostedBoard&) = delete;
  HostedBoard(HostedBoard&&) = delete;
  HostedBoard& operator=(const HostedBoard&) = delete;
  HostedBoard& operator=(HostedBoard&&) = delete;

  template <typename Graph>
  constexpr explicit HostedBoard(Graph g) : board(std::move(g)) {}

  template <ValidDomain... Ds>
    requires requires(BoardType& b) { b.template bind_certs<Ds...>(); }
  [[nodiscard]] auto lock_certs() {
    if (wired) [[unlikely]] {
      trap(TrapReason::CertAlreadyBound);
    }
    wired = true;
    return board.template bind_certs<Ds...>();
  }
};

template <ValidDuct PreprocessInDuct, typename Graph>
  requires CanCouple<Graph, PreprocessInDuct>
constexpr auto make_hosted_board(Graph g) {
  using RawBoard = decltype(make_board<PreprocessInDuct>(g));
  return HostedBoard<RawBoard>(g);
}

template <ValidEntryCert Cert>
class SpinSharedEntry {
  Cert cert;
  mutable struct k_spinlock lock{};

public:
  using InDuct = typename Cert::InDuct;
  using Domain = typename Cert::Domain;

  constexpr explicit SpinSharedEntry(Cert entry_cert) noexcept : cert(std::move(entry_cert)) {}

  SpinSharedEntry(const SpinSharedEntry&) = delete;
  SpinSharedEntry(SpinSharedEntry&&) = delete;
  SpinSharedEntry& operator=(const SpinSharedEntry&) = delete;
  SpinSharedEntry& operator=(SpinSharedEntry&&) = delete;

  [[nodiscard]] bool can_admit() const noexcept {
    k_spinlock_key_t key = k_spin_lock(&lock);
    const bool ok = cert.can_admit();
    k_spin_unlock(&lock, key);
    return ok;
  }

  template <typename... Args>
    requires DuctAccepts<InDuct, Args...>
  [[nodiscard]] bool try_admit(Args&&... args) const {
    k_spinlock_key_t key = k_spin_lock(&lock);
    const bool ok = cert.try_admit(std::forward<Args>(args)...);
    k_spin_unlock(&lock, key);
    return ok;
  }

  template <typename... Args>
    requires DuctAccepts<InDuct, Args...>
  void admit(Args&&... args) const {
    k_spinlock_key_t key = k_spin_lock(&lock);
    cert.admit(std::forward<Args>(args)...);
    k_spin_unlock(&lock, key);
  }
};

template <typename... Args>
class StaticEntryRef {
  const void* ctx{nullptr};
  bool (*can_fn)(const void*) noexcept {nullptr};
  bool (*try_fn)(const void*, Args...) {nullptr};
  void (*admit_fn)(const void*, Args...) {nullptr};

public:
  constexpr StaticEntryRef() noexcept = default;

  template <typename Source>
    requires(!std::same_as<std::remove_cvref_t<Source>, StaticEntryRef>) &&
            requires(const Source& s, Args... as) {
              { s.can_admit() } -> std::same_as<bool>;
              { s.try_admit(std::forward<Args>(as)...) } -> std::same_as<bool>;
              s.admit(std::forward<Args>(as)...);
            }
  constexpr explicit StaticEntryRef(const Source& src) noexcept
      : ctx(std::addressof(src)),
        can_fn([](const void* p) noexcept -> bool {
          return static_cast<const Source*>(p)->can_admit();
        }),
        try_fn([](const void* p, Args... as) -> bool {
          return static_cast<const Source*>(p)->try_admit(std::forward<Args>(as)...);
        }),
        admit_fn([](const void* p, Args... as) -> void {
          static_cast<const Source*>(p)->admit(std::forward<Args>(as)...);
        }) {}

  [[nodiscard]] constexpr bool valid() const noexcept { return ctx != nullptr; }

  [[nodiscard]] bool can_admit() const noexcept {
    if (ctx == nullptr) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
    return can_fn(ctx);
  }

  [[nodiscard]] bool try_admit(Args... args) const {
    if (ctx == nullptr) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
    return try_fn(ctx, std::forward<Args>(args)...);
  }

  void admit(Args... args) const {
    if (ctx == nullptr) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
    admit_fn(ctx, std::forward<Args>(args)...);
  }
};

template <typename T>
concept ValidZephyrDriver =
    requires(T& d) {
      { d.has_ready() } -> std::same_as<bool>;
      { d.conduct_until_quiescent() } -> std::same_as<std::size_t>;
    };

template <ValidZephyrDriver Driver>
std::size_t run_worker_loop(SemDoorbell& bell, Driver& driver, k_timeout_t idle_timeout = K_FOREVER) {
  std::size_t total = 0;
  while (true) {
    total += driver.conduct_until_quiescent();
    if (!bell.wait([&] { return driver.has_ready(); }, idle_timeout)) {
      total += driver.conduct_until_quiescent();
      break;
    }
  }
  return total;
}

} // namespace waveduct::zephyr

#define WAVEDUCT_ZEPHYR_DOORBELL_DEFINE(name) \
  K_SEM_DEFINE(name##_ksem_, 0, 1);           \
  constinit ::waveduct::zephyr::SemDoorbell name{name##_ksem_}
