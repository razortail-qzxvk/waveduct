//===----------------------------------------------------------------------===//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//===----------------------------------------------------------------------===//

export module waveduct:super;
export import :eval;
export import cooldown_arbiter;
import std;

// Super-dimension board materialization, compile-time post-order DAG DFS (`ExtractUriSet`),
// local backpressure readiness probing (`LocalReady`), orthogonal linear capability tokens
// (`EntryCert` for pulse admission, `RWHeadCert` for cut conduction), and same-thread
// multi-lane cooldown scheduling (`RWHead<Arbiter, Certs...>`).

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
template <typename Root>
using UriSetOf = typename ExtractUriSet<Root>::Type;
template <typename Root, ValidDomain TargetDomain>
using UriSetForRoot = FilterUriSet<UriSetOf<Root>, TargetDomain>;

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
  constexpr explicit ToFrameRef(Root* root_ptr) noexcept : root(root_ptr) {}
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
  constexpr explicit ToFrameRefSet(Root* root_ptr) noexcept : root(root_ptr) {}

  template <std::size_t I>
    requires(I < size)
  [[nodiscard]]
  constexpr auto at() const noexcept {
    return ToFrameRef<Root, FrameUris... [I]>{root};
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

// Move-only linear capability token granting exclusive entry pulse-admission rights
// (`can_admit` / `try_admit` / `admit`), decoupled from `Board` container types.
export template <ValidDuct InDuctType, typename Root>
class EntryCert {
public:
  using InDuct = InDuctType;
  using Domain = DuctDomain<InDuctType>;
  using RootType = Root;

private:
  RootType* root{nullptr};

  [[nodiscard]] constexpr RootType& require_live() const noexcept {
    if (root == nullptr) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
    return *root;
  }

public:
  constexpr explicit EntryCert(RootType* root_ptr) noexcept : root(root_ptr) {}

  EntryCert(const EntryCert&) = delete;
  EntryCert& operator=(const EntryCert&) = delete;

  constexpr EntryCert(EntryCert&& other) noexcept : root(std::exchange(other.root, nullptr)) {}

  constexpr EntryCert& operator=(EntryCert&& other) noexcept {
    if (this != std::addressof(other)) {
      root = std::exchange(other.root, nullptr);
    }
    return *this;
  }

  [[nodiscard]] constexpr bool valid() const noexcept { return root != nullptr; }

  [[nodiscard]] constexpr bool can_admit() const noexcept {
    return LocalReady::check(require_live());
  }

  template <typename... CallArgs>
    requires DuctAccepts<InDuct, CallArgs...>
  constexpr bool try_admit(CallArgs&&... args) const {
    auto& r = require_live();
    if (!LocalReady::check(r)) return false;
    push(r, std::forward<CallArgs>(args)...);
    return true;
  }

  template <typename... CallArgs>
    requires DuctAccepts<InDuct, CallArgs...>
  constexpr void admit(CallArgs&&... args) const {
    if (!try_admit(std::forward<CallArgs>(args)...)) [[unlikely]] {
      trap(TrapReason::AdmitBusyViolation);
    }
  }
};

export template <typename Root, typename D>
concept ValidRWHeadTarget =
    ValidDomain<D> &&
    (UriSetForRoot<Root, D>::size > 0);

// Move-only linear capability token granting exclusive cut-conduction rights (`conduct*`)
// over all destination `ToFrame`s belonging to domain `D`, decoupled from `Board`.
export template <typename Root, ValidDomain D>
  requires ValidRWHeadTarget<Root, D>
class RWHeadCert {
public:
  using Domain = D;
  using RootType = Root;
  using UriSet = UriSetForRoot<Root, D>;
  static constexpr std::size_t to_frame_count = UriSet::size;

private:
  RootType* root{nullptr};

  [[nodiscard]] constexpr RootType& require_live() const noexcept {
    if (root == nullptr) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
    return *root;
  }

public:
  constexpr explicit RWHeadCert(RootType* root_ptr) noexcept : root(root_ptr) {}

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

  [[nodiscard]] constexpr auto to_frame_refs() const noexcept {
    return ToFrameRefSet<RootType, UriSet>{std::addressof(require_live())};
  }

  [[nodiscard]] constexpr bool has_ready() const noexcept { return to_frame_refs().has_ready(); }

  [[nodiscard]] constexpr std::size_t ready_count() const noexcept { return to_frame_refs().ready_count(); }

  constexpr std::size_t conduct() const { return to_frame_refs().conduct_once(); }

  constexpr std::size_t conduct(std::size_t budget) const { return to_frame_refs().conduct_budget(budget); }

  constexpr std::size_t conduct_until_quiescent() const { return to_frame_refs().conduct_until_quiescent(); }
};

// Pigeonhole bijection check: `Ds...` must match `BoardType::RWHeadDomains` 1-to-1 without duplicates.
template <typename BoardType, typename... Ds>
concept ValidRWHeadBinding =
    (ValidDomain<Ds> && ...) &&
    (sizeof...(Ds) == BoardType::rw_head_domain_count) &&
    (UniqueTypeList<Ds...>::size == sizeof...(Ds)) &&
    (list_contains_v<typename BoardType::RWHeadDomains, Ds> && ...);

// Zero-overhead passive software circuit board (`sizeof(Board) == Board::root_bytes`,
// naturally `constinit`-capable).
export template <ValidDuct InDuct, ValidDuct OutDuct, typename Root>
class Board;
template <typename DIn, typename... InArgs, typename DOut, typename... OutArgs, typename Root>
class Board<std::type_identity<DIn(InArgs...)>, std::type_identity<DOut(OutArgs...)>, Root> {
  [[no_unique_address]] Root root;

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

  using UriSet = UriSetOf<Root>;
  using RWHeadDomains = decltype([]<typename... FrameUris>(TypeList<FrameUris...>) {
    return UniqueTypeList<typename FrameUris::Type::DestDomain...>{};
  }(UriSet{}));
  using Domains = decltype([]<typename... FrameUris>(TypeList<FrameUris...>) {
    return UniqueTypeList<EntryDomain, typename FrameUris::Type::DestDomain...>{};
  }(UriSet{}));

  static constexpr std::size_t rw_head_domain_count = RWHeadDomains::size;
  static constexpr std::size_t domain_count = Domains::size;
  static constexpr std::size_t to_node_count = UriSet::size;
  static constexpr std::size_t root_bytes = sizeof(Root);
  static constexpr std::size_t register_payload_bytes = []<typename... FrameUris>(TypeList<FrameUris...>) { return (FrameUris::Type::payload_bytes + ... + 0uz); }(UriSet{});
  static constexpr std::size_t register_total_bytes = []<typename... FrameUris>(TypeList<FrameUris...>) { return (FrameUris::Type::total_bytes() + ... + 0uz); }(UriSet{});
  static constexpr std::size_t register_overhead_bytes = register_total_bytes - register_payload_bytes;
  template <ValidDomain D>
  using UriSetFor = UriSetForRoot<Root, D>;
  template <ValidDomain D>
  static constexpr std::size_t to_frame_count_for = UriSetFor<D>::size;

  // `consteval`-only global cut inspection for compile-time chaos model checking;
  // inaccessible at runtime so domain capability boundaries cannot be bypassed.
  [[nodiscard]] consteval auto all_to_frame_refs() noexcept { return ToFrameRefSet<Root, UriSet>{std::addressof(root)}; }

  [[nodiscard]] constexpr auto issue_entry() noexcept {
    return EntryCert<InDuct, Root>{std::addressof(root)};
  }
  template <ValidDomain D>
    requires ValidRWHeadTarget<Root, D>
  [[nodiscard]] constexpr auto issue_rw_head() noexcept {
    return RWHeadCert<Root, D>{std::addressof(root)};
  }
  template <ValidDomain... Ds>
    requires ValidRWHeadBinding<Board, Ds...>
  [[nodiscard]] constexpr auto bind_certs() noexcept {
    return std::tuple<EntryCert<InDuct, Root>, RWHeadCert<Root, Ds>...>{issue_entry(), issue_rw_head<Ds>()...};
  }
};

export template <ValidDuct PreprocessInDuct, typename Graph>
  requires CanCouple<Graph, PreprocessInDuct>
constexpr auto make_board(Graph g) {
  using OutDuct = CoupledDuct<Graph, PreprocessInDuct>;
  using Root = decltype(materialize(g, EndSink{}, PreprocessInDuct{}));
  return Board<PreprocessInDuct, OutDuct, Root>(g);
}

export template <typename PreprocessInDuct, typename Graph>
concept CanMakeBoard = requires(Graph g) { make_board<PreprocessInDuct>(g); };

export template <typename T>
inline constexpr bool is_entry_cert_v = false;
template <ValidDuct InDuct, typename Root>
inline constexpr bool is_entry_cert_v<EntryCert<InDuct, Root>> = true;
export template <typename T>
concept ValidEntryCert = is_entry_cert_v<T>;

export template <typename T>
inline constexpr bool is_rw_head_cert_v = false;
template <typename Root, ValidDomain D>
inline constexpr bool is_rw_head_cert_v<RWHeadCert<Root, D>> = true;
export template <typename T>
concept ValidRWHeadCert = is_rw_head_cert_v<T>;

export template <typename T>
inline constexpr bool is_rw_head_v = false;
export template <typename T>
concept ValidRWHead = is_rw_head_v<T>;
export template <typename T>
concept ValidRWHeadUnit = ValidRWHeadCert<T> || ValidRWHead<T>;

template <typename... Certs>
concept SamePhysicalRWHead =
    (sizeof...(Certs) >= 2) &&
    (ValidRWHeadUnit<Certs> && ...) &&
    (((Certs... [0]::Domain::desc.core == Certs::Domain::desc.core) &&
      (Certs... [0]::Domain::desc.thread == Certs::Domain::desc.thread)) &&
     ...);

// Same-thread multi-lane cooperative multiplexer (`RWHead<Arbiter, Certs...>`):
// - Recursively aggregates `>= 2` `RWHeadCert` leaves or sub-`RWHead` trees (`ValidRWHeadUnit`)
//   sharing the same physical `(core, thread)`.
// - Driven by `Strides<Ss...>` or `Quotas<Qs...>` via `cooldown_arbiter`.
export template <cooldown_arbiter::valid_arbiter Arbiter, typename... Certs>
  requires(Arbiter::size == sizeof...(Certs)) && SamePhysicalRWHead<Certs...>
class RWHead {
public:
  RWHead(const RWHead&) = delete;
  RWHead& operator=(const RWHead&) = delete;
  constexpr RWHead(RWHead&&) noexcept = default;
  constexpr RWHead& operator=(RWHead&&) noexcept = default;

  using Domain = ::waveduct::Domain<Certs... [0]::Domain::desc>;
  using ArbiterType = Arbiter;
  static constexpr std::size_t lane_count = sizeof...(Certs);
  static constexpr auto strides = Arbiter::strides;

private:
  [[no_unique_address]] ProductType<Certs...> certs;
  Arbiter arbiter{};

  constexpr void require_live() const noexcept {
    if (!valid()) [[unlikely]] {
      trap(TrapReason::CertMovedFrom);
    }
  }

  constexpr bool step_once() {
    return arbiter.step(
        [&]<std::size_t I>(std::integral_constant<std::size_t, I>) { return certs.template get<I>().has_ready(); },
        [&]<std::size_t I>(std::integral_constant<std::size_t, I>) {
          if (certs.template get<I>().conduct(1) == 0) [[unlikely]] {
            trap(TrapReason::RegisterStateCorrupted);
          }
        });
  }

public:
  constexpr explicit RWHead(Certs&&... cs) noexcept : certs{{std::move(cs)}...} {
    require_live();
  }

  [[nodiscard]] constexpr bool valid() const noexcept {
    return certs.apply([](const auto&... cs) { return (cs.valid() && ...); });
  }

  [[nodiscard]] constexpr bool has_ready() const noexcept {
    require_live();
    return certs.apply([](const auto&... cs) { return (cs.has_ready() || ...); });
  }

  [[nodiscard]] constexpr std::size_t ready_count() const noexcept {
    require_live();
    return certs.apply([](const auto&... cs) { return (cs.ready_count() + ... + 0uz); });
  }

  constexpr std::size_t conduct() {
    require_live();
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

template <cooldown_arbiter::valid_arbiter Arbiter, typename... Certs>
  requires(Arbiter::size == sizeof...(Certs)) && SamePhysicalRWHead<Certs...>
inline constexpr bool is_rw_head_v<RWHead<Arbiter, Certs...>> = true;

export template <cooldown_arbiter::valid_arbiter Arbiter, typename... Certs>
  requires(Arbiter::size == sizeof...(Certs)) && SamePhysicalRWHead<Certs...>
[[nodiscard]] constexpr auto make_rw_head(Certs... certs) noexcept {
  return RWHead<Arbiter, Certs...>(std::move(certs)...);
}

} // namespace waveduct
