//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:eval;
import std;
export import :to;

// Direct synchronous evaluator (`eval`) for cut-free monochrome graphs (`!has_cut`).
// Graphs containing cross-domain `to` transitions or intra-domain `yield` cuts are
// statically rejected and must be materialized via `make_board`.

namespace waveduct {

template <ValidDuct InDuct, ValidDomain DOut, typename... OutTs, typename Graph, typename... CallArgs>
constexpr decltype(auto) eval_impl(std::type_identity<DOut(OutTs...)>, Graph g, CallArgs&&... args) {
  std::optional<std::tuple<typename SlotArgBox<OutTs>::Stored...>> res{};
  auto frame = materialize(g | then([&](auto&&... vs) { res.emplace(SlotArgBox<OutTs>::pack(std::forward<decltype(vs)>(vs))...); }), EndSink{}, InDuct{});
  push(frame, std::forward<CallArgs>(args)...);
  if constexpr (sizeof...(OutTs) == 1) {
    using T = OutTs... [0];
    return static_cast<T>(SlotArgBox<T>::unpack(std::get<0>(*res)));
  } else if constexpr (sizeof...(OutTs) >= 2) {
    return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      return std::tuple<OutTs...>(SlotArgBox<OutTs>::unpack(std::get<Is>(*res))...);
    }(std::index_sequence_for<OutTs...>{});
  }
}

export template <typename InDuct, typename Graph>
concept MonochromeGraph = ValidDuct<InDuct> && CanCouple<Graph, InDuct> && (!has_cut(std::type_identity<Graph>{}, InDuct{}));

export template <ValidDuct InDuct, typename Graph, typename... CallArgs>
  requires MonochromeGraph<InDuct, Graph> && DuctAccepts<InDuct, CallArgs...>
constexpr decltype(auto) eval(Graph g, CallArgs&&... args) {
  return eval_impl<InDuct>(CoupledDuct<Graph, InDuct>{}, g, std::forward<CallArgs>(args)...);
}

template <ValidDomain D, typename... CallArgs>
using DeducedInDuct = std::type_identity<D(std::conditional_t<std::is_lvalue_reference_v<CallArgs>, CallArgs, std::decay_t<CallArgs>>...)>;

export template <ValidDomain D, typename Graph, typename... CallArgs>
  requires MonochromeGraph<DeducedInDuct<D, CallArgs...>, Graph> && DuctAccepts<DeducedInDuct<D, CallArgs...>, CallArgs...>
constexpr decltype(auto) eval(Graph g, CallArgs&&... args) {
  using InDuct = DeducedInDuct<D, CallArgs...>;
  return eval_impl<InDuct>(CoupledDuct<Graph, InDuct>{}, g, std::forward<CallArgs>(args)...);
}

export template <typename... Ts>
inline constexpr bool is_evaluable = false;

export template <ValidDomain D, typename... CallArgs, typename Graph>
inline constexpr bool is_evaluable<std::type_identity<D(CallArgs...)>, Graph> =
    requires(Graph&& g, CallArgs&&... args) {
      eval<std::type_identity<D(CallArgs...)>>(std::forward<Graph>(g), std::forward<CallArgs>(args)...);
    };

export template <ValidDomain D, typename Graph, typename... CallArgs>
inline constexpr bool is_evaluable<D, Graph, CallArgs...> =
    requires(Graph&& g, CallArgs&&... args) {
      eval<D>(std::forward<Graph>(g), std::forward<CallArgs>(args)...);
    };

export template <typename... Ts>
concept Evaluable = is_evaluable<Ts...>;

} // namespace waveduct
