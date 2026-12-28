//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module cooldown_arbiter;
import std;

// Standalone deterministic relative-cooldown stride arbiter.
// - Zero dataflow-graph, thread, or OS dependencies.
// - Two static scheduling policies:
//   1. `Strides<S0, S1, ...>`: direct post-execution cooldown strides per channel.
//   2. `Quotas<Q0, Q1, ...>`: relative firing quotas converted at compile time
//      into exact overflow-checked LCM strides (`stride_i = LCM / Q_i`).
// - Guarantees:
//   1. Bounded state (`cooldowns[i]` always in `[0, max(stride)]`, zero wrap-around).
//   2. Work-conserving without credit hoarding (idle channels cap at cooldown `0`).
//   3. Deterministic tie-breaking (higher-stride / lower-rate channels win ties).

export namespace cooldown_arbiter {

template <std::size_t... Ss>
consteval bool valid_strides() noexcept {
  return (sizeof...(Ss) >= 2) && ((Ss >= 1) && ...);
}

template <std::size_t... Qs>
consteval std::size_t quota_lcm() noexcept {
  if constexpr (sizeof...(Qs) < 2 || !((Qs >= 1) && ...)) {
    return 0;
  } else {
    const std::size_t quotas[] = {Qs...};
    std::size_t lcm = quotas[0];

    for (std::size_t i = 1; i < sizeof...(Qs); ++i) {
      const std::size_t q = quotas[i];
      const std::size_t common = std::gcd(lcm, q);
      const std::size_t extra_factor = q / common;

      if (lcm > std::numeric_limits<std::size_t>::max() / extra_factor) {
        return 0;
      }
      lcm *= extra_factor;
    }
    return lcm;
  }
}

template <std::size_t... Qs>
consteval bool valid_quotas() noexcept {
  return quota_lcm<Qs...>() != 0;
}

template <std::size_t... Ss>
  requires(valid_strides<Ss...>())
class strides_arbiter {
public:
  static constexpr std::size_t size = sizeof...(Ss);
  static constexpr std::array<std::size_t, size> strides{Ss...};

private:
  std::array<std::size_t, size> cooldowns{};

public:
  constexpr strides_arbiter() = default;

  [[nodiscard]] constexpr const std::array<std::size_t, size>& current_cooldowns() const noexcept {
    return cooldowns;
  }

  [[nodiscard]] constexpr std::optional<std::size_t> try_pick(const std::array<bool, size>& ready) noexcept {
    std::size_t min_cd = std::numeric_limits<std::size_t>::max();
    bool any_ready = false;

    for (std::size_t i = 0; i < size; ++i) {
      if (ready[i]) {
        any_ready = true;
        if (cooldowns[i] < min_cd) {
          min_cd = cooldowns[i];
        }
      }
    }
    if (!any_ready) return std::nullopt;

    if (min_cd > 0) {
      for (std::size_t i = 0; i < size; ++i) {
        cooldowns[i] = (cooldowns[i] > min_cd) ? (cooldowns[i] - min_cd) : 0uz;
      }
    }

    std::size_t winner = 0;
    std::size_t best_stride = 0;
    for (std::size_t i = 0; i < size; ++i) {
      if (ready[i] && cooldowns[i] == 0 && strides[i] > best_stride) {
        best_stride = strides[i];
        winner = i;
      }
    }

    cooldowns[winner] = strides[winner];
    return winner;
  }

  template <typename ReadyFn, typename FireFn>
  constexpr bool step(ReadyFn&& is_ready, FireFn&& fire) {
    const auto ready = [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      return std::array<bool, size>{static_cast<bool>(is_ready(std::integral_constant<std::size_t, Is>{}))...};
    }(std::make_index_sequence<size>{});

    const auto winner = try_pick(ready);
    if (!winner) return false;

    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      ((Is == *winner ? (fire(std::integral_constant<std::size_t, Is>{}), 0uz) : 0uz), ...);
    }(std::make_index_sequence<size>{});
    return true;
  }
};

template <std::size_t... Qs>
  requires(valid_quotas<Qs...>())
class quotas_arbiter : public strides_arbiter<(quota_lcm<Qs...>() / Qs)...> {
public:
  static constexpr std::array<std::size_t, sizeof...(Qs)> quotas{Qs...};
};

} // namespace cooldown_arbiter

export template <std::size_t... Ss>
  requires(cooldown_arbiter::valid_strides<Ss...>())
struct Strides : cooldown_arbiter::strides_arbiter<Ss...> {};

export template <std::size_t... Qs>
  requires(cooldown_arbiter::valid_quotas<Qs...>())
struct Quotas : cooldown_arbiter::quotas_arbiter<Qs...> {};

export namespace cooldown_arbiter {

template <typename T>
inline constexpr bool is_arbiter_v = false;
template <std::size_t... Ss>
inline constexpr bool is_arbiter_v<Strides<Ss...>> = true;
template <std::size_t... Qs>
inline constexpr bool is_arbiter_v<Quotas<Qs...>> = true;

template <typename T>
concept valid_arbiter = is_arbiter_v<T>;

} // namespace cooldown_arbiter
