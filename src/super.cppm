//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:super;
export import :eval;
import std;

// Super-dimension board materialization, compile-time post-order DAG DFS (`ExtractUriSet`),
// local backpressure readiness probing (`LocalReady`), bijective domain capability
// certificates (`RWHeadCert`), and same-thread multi-lane quota scheduling (`RWHead`).

namespace waveduct {

template <typename... Ts>
struct TypeList {
  static constexpr std::size_t size = sizeof...(Ts);
};
template <typename... Lists>
struct TypeListsImpl;
template <>
struct TypeListsImpl<> {
  using Type = TypeList<>;
};
template <typename... As>
struct TypeListsImpl<TypeList<As...>> {
  using Type = TypeList<As...>;
};
template <typename... As, typename... Bs, typename... Rest>
struct TypeListsImpl<TypeList<As...>, TypeList<Bs...>, Rest...> {
  using Type = typename TypeListsImpl<TypeList<As..., Bs...>, Rest...>::Type;
};
template <typename... Lists>
using TypeLists = typename TypeListsImpl<Lists...>::Type;
template <typename List, typename T>
inline constexpr bool list_contains_v = false;
template <typename... Ts, typename T>
inline constexpr bool list_contains_v<TypeList<Ts...>, T> = (std::same_as<Ts, T> || ...);
template <typename Acc, typename... Rem>
struct UniqueListImpl {
  using Type = Acc;
};
template <typename... AccTs, typename Head, typename... Tail>
struct UniqueListImpl<TypeList<AccTs...>, Head, Tail...> {
  using NextAcc = std::conditional_t<list_contains_v<TypeList<AccTs...>, Head>, TypeList<AccTs...>, TypeList<AccTs..., Head>>;
  using Type = typename UniqueListImpl<NextAcc, Tail...>::Type;
};
template <typename... Ts>
using UniqueTypeList = typename UniqueListImpl<TypeList<>, Ts...>::Type;

// Zero-storage compile-time member access paths (`Uri`) into the nested `Board` root frame.
struct StepDown {
  template <typename Node>
  static constexpr auto& step(Node& n) noexcept {
    return n.downstream;
  }
};
template <std::size_t I>
struct StepBranch {
  template <typename Node>
  static constexpr auto& step(Node& n) noexcept {
    return n.branches.template get<I>();
  }
};
template <typename... Steps>
struct Uri;
template <>
struct Uri<> {
  template <typename Cur>
  static constexpr auto& locate(Cur& cur) noexcept {
    return cur;
  }
};
template <typename S0, typename... SRest>
struct Uri<S0, SRest...> {
  template <typename Cur>
  static constexpr auto& locate(Cur& cur) noexcept {
    return Uri<SRest...>::locate(S0::step(cur));
  }
};
template <typename CurUri, typename NextStep>
using AppendStep = decltype([]<typename... Steps>(Uri<Steps...>) {
  return Uri<Steps..., NextStep>{};
}(CurUri{}));

// Post-order DAG DFS over the materialized frame tree (`DownList` precedes `SelfList`):
// orders downstream cuts ahead of upstream cuts so `conduct` drains in-flight waves
// in reverse-topological order before admitting upstream stages.
template <typename To, typename CurUri>
struct ToFrameUri {
  using Type = To;

  template <typename Root>
  static constexpr Type& locate(Root& root) noexcept {
    return CurUri::locate(root);
  }
};
template <typename Node, typename CurUri = Uri<>>
struct ExtractUriSet {
  using Type = TypeList<>;
};
template <typename Fn, typename Succ, typename CurUri>
struct ExtractUriSet<ThenFrame<Fn, Succ>, CurUri> {
  using Type = typename ExtractUriSet<Succ, AppendStep<CurUri, StepDown>>::Type;
};
template <ValidDuct InDuct, typename Selector, typename Succ, typename BranchesBox, typename CurUri>
struct ExtractUriSet<RouteFrame<InDuct, Selector, Succ, BranchesBox>, CurUri> {
  using Branches = typename RouteFrame<InDuct, Selector, Succ, BranchesBox>::Branches;
  using DownList = typename ExtractUriSet<Succ, AppendStep<CurUri, StepDown>>::Type;
  using BranchesList = typename ExtractUriSet<Branches, CurUri>::Type;
  using Type = TypeLists<DownList, BranchesList>;
};
template <ValidDuct InDuct, typename Succ, typename BranchesBox, typename CurUri>
struct ExtractUriSet<WhenFrame<InDuct, Succ, BranchesBox>, CurUri> {
  using Branches = typename WhenFrame<InDuct, Succ, BranchesBox>::Branches;
  using DownList = typename ExtractUriSet<Succ, AppendStep<CurUri, StepDown>>::Type;
  using BranchesList = typename ExtractUriSet<Branches, CurUri>::Type;
  using Type = TypeLists<DownList, BranchesList>;
};
template <ValidDuct InDuct, ValidDomain DestDomain, ValidToSpec Spec, typename Succ, typename CurUri>
struct ExtractUriSet<ToFrame<InDuct, DestDomain, Spec, Succ>, CurUri> {
  using SelfList = TypeList<ToFrameUri<ToFrame<InDuct, DestDomain, Spec, Succ>, CurUri>>;
  using DownList = typename ExtractUriSet<Succ, AppendStep<CurUri, StepDown>>::Type;
  using Type = TypeLists<DownList, SelfList>;
};
template <std::size_t... Is, typename... BranchTs, typename CurUri>
struct ExtractUriSet<ProductBox<std::index_sequence<Is...>, BranchTs...>, CurUri> {
  using Type = TypeLists<typename ExtractUriSet<BranchTs, AppendStep<CurUri, StepBranch<Is>>>::Type...>;
};
template <typename Set, ValidDomain TargetDomain>
using FilterUriSet = decltype([]<typename... FrameUris>(TypeList<FrameUris...>) {
  return TypeLists<std::conditional_t<std::same_as<typename FrameUris::Type::DestDomain, TargetDomain>, TypeList<FrameUris>, TypeList<>>...>{};
}(Set{}));

// Non-destructive downstream readiness probe across a synchronous local segment:
// verifies that no intervening async SESE envelope is busy and every reachable
// next-hop `ToFrame` register can accept a push (`TripleBuffer` always returns true).
struct LocalReady {
  static constexpr bool check(EndSink&) noexcept { return true; }
  template <ValidDuct InDuct, ValidDomain DestDomain, ValidToSpec Spec, typename Succ>
  static constexpr bool check(ToFrame<InDuct, DestDomain, Spec, Succ>& frame) noexcept { return frame.can_push(); }
  template <typename Fn, typename Succ>
  static constexpr bool check(ThenFrame<Fn, Succ>& frame) noexcept { return check(frame.downstream); }
  template <ValidDuct InDuct, typename Selector, typename Succ, typename BranchesBox>
  static constexpr bool check(RouteFrame<InDuct, Selector, Succ, BranchesBox>& frame) noexcept { return frame.state.is_idle() && check(frame.downstream); }
  template <ValidDuct InDuct, typename Succ, typename BranchesBox>
  static constexpr bool check(WhenFrame<InDuct, Succ, BranchesBox>& frame) noexcept { return frame.state.is_idle() && check(frame.downstream); }
  template <typename Frame>
  static constexpr bool check(MergePort<Frame>& port) noexcept { return check(port.owner->downstream); }
  template <typename Frame, std::size_t I>
  static constexpr bool check(JoinPort<Frame, I>& port) noexcept { return port.owner->state.has_other_pending() || check(port.owner->downstream); }
};
template <ValidDuct InDuct, ValidDomain DestDomain, ValidToSpec Spec, typename Succ>
[[nodiscard]]
constexpr bool can_push_to_downstream(ToFrame<InDuct, DestDomain, Spec, Succ>& frame) noexcept {
  return frame.is_valid() && LocalReady::check(frame.downstream);
}
template <ValidDuct InDuct, ValidDomain DestDomain, ValidToSpec Spec, typename Succ>
constexpr bool try_push_to_downstream(ToFrame<InDuct, DestDomain, Spec, Succ>& frame) {
  if (!can_push_to_downstream(frame)) return false;
  push_to_downstream(frame);
  return true;
}
template <typename Root, typename FrameUri>
class ToFrameRef {
  Root* root;
  [[nodiscard]] constexpr typename FrameUri::Type& frame() const noexcept { return FrameUri::locate(*root); }

public:
  using Type = typename FrameUri::Type;
  constexpr explicit ToFrameRef(Root* root) noexcept : root(root) {}
  [[nodiscard]] constexpr bool ready() const noexcept { return can_push_to_downstream(frame()); }
  constexpr bool conduct() const { return try_push_to_downstream(frame()); }
};

template <typename Root, typename Set>
class ToFrameRefSet;
template <typename Root, typename... FrameUris>
class ToFrameRefSet<Root, TypeList<FrameUris...>> {
  Root* root;

public:
  static constexpr std::size_t size = sizeof...(FrameUris);
  constexpr explicit ToFrameRefSet(Root* root) noexcept : root(root) {}

  template <std::size_t I>
    requires(I < size)
  [[nodiscard]]
  constexpr auto at() const noexcept {
    return ToFrameRef<Root, FrameUris... [I]> { root };
  }

  template <typename Fn>
  constexpr void for_each(Fn&& fn) const {
    (fn(ToFrameRef<Root, FrameUris>{root}), ...);
  }

  [[nodiscard]]
  constexpr bool has_ready() const noexcept {
    return (ToFrameRef<Root, FrameUris>{root}.ready() || ...);
  }

  [[nodiscard]]
  constexpr std::size_t ready_count() const noexcept {
    return (static_cast<std::size_t>(ToFrameRef<Root, FrameUris>{root}.ready()) + ... + 0uz);
  }

  constexpr std::size_t conduct_once() const {
    std::size_t fired = 0;
    ((ToFrameRef<Root, FrameUris>{root}.conduct() ? ++fired : 0uz), ...);
    return fired;
  }

  constexpr std::size_t conduct_budget(std::size_t budget) const {
    std::size_t fired = 0;
    while (fired < budget) {
      std::size_t step = 0;
      (([&] {
         if (fired < budget && ToFrameRef<Root, FrameUris>{root}.conduct()) {
           ++fired;
           ++step;
         }
       }()),
       ...);
      if (step == 0) break;
    }
    return fired;
  }

  constexpr std::size_t conduct_until_quiescent() const {
    std::size_t total = 0;
    while (true) {
      const auto step = conduct_once();
      if (step == 0) break;
      total += step;
    }
    return total;
  }
};

// Move-only linear capability token granting exclusive driving rights for domain `D`:
// - Exposes `admit` / `try_admit` / `can_admit` iff `D == BoardType::EntryDomain`.
// - Exposes `conduct` / `has_ready` / `ready_count` iff `D` owns destination `ToFrame` cuts.
export template <typename BoardType, ValidDomain D>
class RWHeadCert {
public:
  using Board = BoardType;
  using Domain = D;
  using RootType = typename BoardType::RootType;
  static constexpr bool is_entry_domain = std::same_as<D, typename BoardType::EntryDomain>;
  static constexpr std::size_t to_frame_count = BoardType::template to_frame_count_for<D>;
  static constexpr bool has_to_frames = (to_frame_count > 0);

private:
  RootType* root{nullptr};

  [[nodiscard]] constexpr RootType& require_live() const noexcept {
    if (root == nullptr) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
    return *root;
  }

public:
  constexpr explicit RWHeadCert(RootType* root) noexcept : root(root) {}

  RWHeadCert(const RWHeadCert&) = delete;
  RWHeadCert& operator=(const RWHeadCert&) = delete;

  constexpr RWHeadCert(RWHeadCert&& other) noexcept : root(std::exchange(other.root, nullptr)) {}

  constexpr RWHeadCert& operator=(RWHeadCert&& other) noexcept {
    if (this != std::addressof(other)) {
      root = std::exchange(other.root, nullptr);
    }
    return *this;
  }

  [[nodiscard]] constexpr bool valid() const noexcept { return root != nullptr; }

  [[nodiscard]] constexpr bool can_admit() const noexcept
    requires is_entry_domain
  { return LocalReady::check(require_live()); }

  template <typename... CallArgs>
    requires is_entry_domain && DuctAccepts<typename BoardType::InDuct, CallArgs...>
  constexpr bool try_admit(CallArgs&&... args) const {
    auto& r = require_live();
    if (!LocalReady::check(r)) return false;
    push(r, std::forward<CallArgs>(args)...);
    return true;
  }

  template <typename... CallArgs>
    requires is_entry_domain && DuctAccepts<typename BoardType::InDuct, CallArgs...>
  constexpr void admit(CallArgs&&... args) const {
    if (!try_admit(std::forward<CallArgs>(args)...)) [[unlikely]] {
      trap(TrapReason::AdmitBusyViolation);
    }
  }

  [[nodiscard]] constexpr auto to_frame_refs() const noexcept
    requires has_to_frames
  { return ToFrameRefSet<RootType, typename BoardType::template UriSetFor<D>>{std::addressof(require_live())}; }

  [[nodiscard]] constexpr bool has_ready() const noexcept
    requires has_to_frames
  { return to_frame_refs().has_ready(); }

  [[nodiscard]] constexpr std::size_t ready_count() const noexcept
    requires has_to_frames
  { return to_frame_refs().ready_count(); }

  constexpr std::size_t conduct() const
    requires has_to_frames
  { return to_frame_refs().conduct_once(); }

  constexpr std::size_t conduct(std::size_t budget) const
    requires has_to_frames
  { return to_frame_refs().conduct_budget(budget); }

  constexpr std::size_t conduct_until_quiescent() const
    requires has_to_frames
  { return to_frame_refs().conduct_until_quiescent(); }
};

// Pigeonhole bijection check: `Ds...` must match `BoardType::Domains` 1-to-1 without duplicates.
template <typename BoardType, typename... Ds>
concept ValidCertBinding =
    (sizeof...(Ds) >= 1) &&
    (ValidDomain<Ds> && ...) &&
    (sizeof...(Ds) == BoardType::domain_count) &&
    (UniqueTypeList<Ds...>::size == sizeof...(Ds)) &&
    (list_contains_v<typename BoardType::Domains, Ds> && ...);

// Immovable materialized software circuit board.
export template <ValidDuct InDuct, ValidDuct OutDuct, typename Root>
class Board;
template <typename DIn, typename... InArgs, typename DOut, typename... OutArgs, typename Root>
class Board<std::type_identity<DIn(InArgs...)>, std::type_identity<DOut(OutArgs...)>, Root> {
  [[no_unique_address]] Root root;
  bool certs_bound{false};

public:
  Board(const Board&) = delete;
  Board(Board&&) = delete;
  Board& operator=(const Board&) = delete;
  Board& operator=(Board&&) = delete;

  template <typename Graph>
  constexpr explicit Board(Graph g) : root(materialize(g, EndSink{}, InDuct{})) {}

  using InDuct = std::type_identity<DIn(InArgs...)>;
  using OutDuct = std::type_identity<DOut(OutArgs...)>;
  using EntryDomain = DIn;
  using ExitDomain = DOut;
  using RootType = Root;

  using UriSet = typename ExtractUriSet<Root>::Type;
  using Domains = decltype([]<typename... FrameUris>(TypeList<FrameUris...>) { return UniqueTypeList<EntryDomain, typename FrameUris::Type::DestDomain...>{}; }(UriSet{}));

  static constexpr std::size_t domain_count = Domains::size;
  static constexpr std::size_t to_node_count = UriSet::size;
  static constexpr std::size_t root_bytes = sizeof(Root);
  static constexpr std::size_t register_payload_bytes = []<typename... FrameUris>(TypeList<FrameUris...>) { return (FrameUris::Type::payload_bytes + ... + 0uz); }(UriSet{});
  static constexpr std::size_t register_total_bytes = []<typename... FrameUris>(TypeList<FrameUris...>) { return (FrameUris::Type::total_bytes() + ... + 0uz); }(UriSet{});
  static constexpr std::size_t register_overhead_bytes = register_total_bytes - register_payload_bytes;
  template <ValidDomain D>
  using UriSetFor = FilterUriSet<UriSet, D>;
  template <ValidDomain D>
  static constexpr std::size_t to_frame_count_for = UriSetFor<D>::size;

  // `consteval`-only global cut inspection for compile-time chaos model checking;
  // inaccessible at runtime so domain capability boundaries cannot be bypassed.
  [[nodiscard]] consteval auto all_to_frame_refs() noexcept { return ToFrameRefSet<Root, UriSet>{std::addressof(root)}; }

  template <ValidDomain... Ds>
    requires ValidCertBinding<Board, Ds...>
  [[nodiscard]] constexpr auto bind_certs() {
    if (certs_bound) [[unlikely]] {
      trap(TrapReason::CertAlreadyBound);
    }
    certs_bound = true;
    return std::tuple<RWHeadCert<Board, Ds>...>{RWHeadCert<Board, Ds>{std::addressof(root)}...};
  }
};
export template <ValidDuct PreprocessInDuct, typename Graph>
  requires CanCouple<Graph, PreprocessInDuct>
constexpr auto make_board(Graph g) {
  using OutDuct = CoupledDuct<Graph, PreprocessInDuct>;
  using Root = decltype(materialize(g, EndSink{}, PreprocessInDuct{}));
  return Board<PreprocessInDuct, OutDuct, Root>(g);
}

// Same-thread multi-lane cooperative multiplexer (`RWHead`):
// - Aggregates `>= 2` non-entry `RWHeadCert`s sharing the same physical `(core, thread)`
//   (across distinct `Domain::lane<Id>`s on one or multiple `Board`s).
// - Converts integer `Quotas...` into exact compile-time LCM `strides` and advances ready
//   lanes via work-conserving relative cooldowns (higher-stride slower lanes win ties).
template <typename T>
constexpr bool is_rw_head_cert_v = false;
template <typename BoardType, ValidDomain D>
constexpr bool is_rw_head_cert_v<RWHeadCert<BoardType, D>> = true;

template <typename T>
concept ValidCoopCert =
    is_rw_head_cert_v<T> &&
    (!T::is_entry_domain) &&
    T::has_to_frames;

template <typename... Certs>
concept SamePhysicalRWHead =
    (sizeof...(Certs) >= 2) &&
    (ValidCoopCert<Certs> && ...) &&
    (((Certs... [0]::Domain::desc.core == Certs::Domain::desc.core) &&
      (Certs... [0]::Domain::desc.thread == Certs::Domain::desc.thread)) &&
     ...);

template <std::size_t... Quotas>
consteval bool valid_quotas() noexcept {
  if constexpr (sizeof...(Quotas) < 2 || !((Quotas >= 1) && ...)) {
    return false;
  } else {
    std::size_t acc = 1;
    for (std::size_t q : {Quotas...}) {
      const std::size_t g = std::gcd(acc, q);
      const std::size_t step = acc / g;
      if (step > std::numeric_limits<std::size_t>::max() / q) return false;
      acc = step * q;
    }
    return true;
  }
}

template <std::size_t... Quotas>
  requires(valid_quotas<Quotas...>())
consteval auto compute_strides() noexcept {
  std::size_t total_lcm = 1;
  for (std::size_t q : {Quotas...}) {
    total_lcm = (total_lcm / std::gcd(total_lcm, q)) * q;
  }
  return std::array<std::size_t, sizeof...(Quotas)>{(total_lcm / Quotas)...};
}

export template <typename QuotaSeq, typename... Certs>
class RWHead;

template <std::size_t... Quotas, typename... Certs>
  requires(sizeof...(Quotas) == sizeof...(Certs)) &&
          (valid_quotas<Quotas...>()) &&
          SamePhysicalRWHead<Certs...>
class RWHead<std::index_sequence<Quotas...>, Certs...> {
public:
  static constexpr std::size_t lane_count = sizeof...(Certs);
  static constexpr std::array<std::size_t, lane_count> quotas{Quotas...};
  static constexpr std::array<std::size_t, lane_count> strides = compute_strides<Quotas...>();

private:
  [[no_unique_address]] ProductType<Certs...> certs;
  std::array<std::size_t, lane_count> cooldowns{};

  constexpr void require_live() const noexcept {
    if (!valid()) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
  }

  constexpr bool step_once() {
    require_live();

    std::array<bool, lane_count> ready{};
    std::size_t min_cd = std::numeric_limits<std::size_t>::max();
    bool any_ready = false;

    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      (([&] {
         if (certs.template get<Is>().has_ready()) {
           ready[Is] = true;
           any_ready = true;
           if (cooldowns[Is] < min_cd) {
             min_cd = cooldowns[Is];
           }
         }
       }()),
       ...);
    }(std::make_index_sequence<lane_count>{});

    if (!any_ready) return false;

    if (min_cd > 0) {
      for (std::size_t i = 0; i < lane_count; ++i) {
        cooldowns[i] = (cooldowns[i] > min_cd) ? (cooldowns[i] - min_cd) : 0uz;
      }
    }

    std::size_t winner = 0;
    std::size_t best_stride = 0;
    for (std::size_t i = 0; i < lane_count; ++i) {
      if (ready[i] && cooldowns[i] == 0 && strides[i] > best_stride) {
        best_stride = strides[i];
        winner = i;
      }
    }

    std::size_t fired = 0;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      ((Is == winner ? (fired = certs.template get<Is>().conduct(1), 0uz) : 0uz), ...);
    }(std::make_index_sequence<lane_count>{});

    if (fired == 0) [[unlikely]] {
      trap(TrapReason::RegisterStateCorrupted);
    }
    cooldowns[winner] = strides[winner];
    return true;
  }

public:
  constexpr explicit RWHead(Certs&&... cs) noexcept : certs{{std::move(cs)}...} {
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      if (!(certs.template get<Is>().valid() && ...)) [[unlikely]] {
        trap(TrapReason::CertMovedFrom);
      }
    }(std::make_index_sequence<lane_count>{});
  }

  RWHead(const RWHead&) = delete;
  RWHead& operator=(const RWHead&) = delete;
  constexpr RWHead(RWHead&&) noexcept = default;
  constexpr RWHead& operator=(RWHead&&) noexcept = default;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      return (certs.template get<Is>().valid() && ...);
    }(std::make_index_sequence<lane_count>{});
  }

  [[nodiscard]] constexpr bool has_ready() const noexcept {
    require_live();
    return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      return (certs.template get<Is>().has_ready() || ...);
    }(std::make_index_sequence<lane_count>{});
  }

  [[nodiscard]] constexpr std::size_t ready_count() const noexcept {
    require_live();
    return [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      return (certs.template get<Is>().ready_count() + ... + 0uz);
    }(std::make_index_sequence<lane_count>{});
  }

  constexpr std::size_t conduct() {
    return step_once() ? 1uz : 0uz;
  }

  constexpr std::size_t conduct(std::size_t budget) {
    require_live();
    std::size_t fired = 0;
    while (fired < budget && step_once()) {
      ++fired;
    }
    return fired;
  }

  constexpr std::size_t conduct_until_quiescent() {
    require_live();
    std::size_t total = 0;
    while (step_once()) {
      ++total;
    }
    return total;
  }
};

export template <std::size_t... Quotas, typename... Certs>
  requires(sizeof...(Quotas) == sizeof...(Certs)) &&
          (valid_quotas<Quotas...>()) &&
          SamePhysicalRWHead<Certs...>
[[nodiscard]] constexpr auto make_rw_head(Certs... certs) noexcept {
  return RWHead<std::index_sequence<Quotas...>, Certs...>(std::move(certs)...);
}

} // namespace waveduct
