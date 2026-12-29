# waveduct

[English](README.md) | **简体中文**

[![CI](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml/badge.svg)](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/github/1499178868.svg)](https://doi.org/10.5281/zenodo.25315247)
[![License](https://img.shields.io/badge/License-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)
[![C++26 Modules](https://img.shields.io/badge/C%2B%2B26-Modules%20(Clang%2023%2B)-00599C.svg)](#工具链基线与下游集成)
[![C++23 / Zephyr](https://img.shields.io/badge/C%2B%2B23-Headers%20%2F%20Zephyr%20(GCC%2014.3%2B)-7B42BC.svg)](#工具链基线与下游集成)

`waveduct` 将**带执行域类型的单入口单出口（SESE）因果数据流图**在编译期原地物化为零堆分配、内存地址恒定的**“静态软件电路板”**（`Board`），配套按硬件拓扑自动分级推导的无锁 SPSC 寄存器底座（`ShiftRegister`、`TripleBuffer`）、正交线性能力凭证（`EntryCert`、`RWHeadCert`）与确定性同线程多舱冷却仲裁器（`CooldownArbiter`、`RWHead`）。

本项目在单一主分支上同步提供 **C++26 Modules**（`src/*.cppm`，`waveduct::waveduct`）与 **Freestanding C++23 Header-Only / 原生 Zephyr RTOS 模块**（`include/waveduct/*.hpp` + `zephyr/`，`waveduct::headers` / `CONFIG_WAVEDUCT`）双轨发行形态，面向高频裸机控制、RTOS 固件与异构多核（SMP/AMP）嵌入式系统——在这里，最坏执行时间（WCET）、零动态内存分配、精确可控的同步屏障开销与 `consteval` 跨核混沌模型检验优先于运行期动态通用性。

> **分支说明**：主线 `master` 承载 `v0.2+` / `v0.3+` 三维域类型化 GALS `Board` 架构；早期单核 `frontier` 波前步进器完结版内核（支持跨 `when`/`yield` 非平凡析构载荷）归档于 [`v0.1`](https://github.com/razortail-qzxvk/waveduct/tree/v0.1) 分支（`v0.1.2`）。

---

## 工程契约与非目标声明

为换取编译期与指令周期级的确定性，`waveduct` 遵循以下工程边界：

- **由嵌入式与工业控制场景驱动**：演进服务于裸机高频控制、RTOS（Zephyr）与异构多核固件实战，不追求通用动态任务图特性堆砌。
- **静态 GALS 拓扑与 SESE 域守恒**：计算图拓扑与执行域管道（`std::type_identity<Domain(Args...)>`）在编译期固定。`then`、`route`、`match` 与 `when` 严格保证进出域一致；**全语言唯 `to` 原语允许切域**，不支持运行期动态改图。
- **零额外管理开销与按拓扑自动分级同步**：`Board`（`sizeof(Board) == Board::root_bytes`）、`WhenFrame`、`RouteFrame`、`ShiftRegister` 与 `TripleBuffer` 均不可移动、支持 `constinit` 静态段常驻并经 C++17 强制拷贝消除原地构造。无切口同域子图直穿为零原子指令、零状态字节；跨域 `to` 自动编译期推导 `single_thread`（普通非原子读写 + 编译期自动静默门铃回调）、`same_core`（`relaxed` + `atomic_signal_fence`，零硬件总线屏障）或 `cross_core`（`acquire`/`release` + `128 B` 缓存行隔离）。
- **上下半部分离与正交线性凭证**：Freestanding 上半部内核零 OS 头文件依赖，将入口点火权 `EntryCert<InDuct, Root>` 与切口放电步进权 `RWHeadCert<Root, D>` 彻底解耦；平台下半部适配层（如面向 Zephyr RTOS 的 `<waveduct/zephyr_host.hpp>`）按需封装 `SpinSharedEntry` MPSC 自旋锁共享入口、ISR 安全 `SemDoorbell` 信号量门铃、`.rodata` 零分配类型擦除跳板 `StaticEntryRef` / `make_static_entry_ref` 以及清仓或双轨节拍驱动循环。
- **有界 Kahn 背压网络与覆盖采样分立**：`to<Dest, Cap>()`（`ShiftRegister`）配合异步 SESE 1 字节单波锁构成无损保序的**有界 Kahn 进程网络**；`to<Dest, TripleBuffer>()` 显式脱离 Kahn 模型，为“快写远快于慢读”场景提供写侧 Wait-Free 最新截面覆盖。
- **无异常安全陷阱与 `v1.0` 前演进自由**：原生兼容 `-fno-exceptions -fno-rtti` 且零 `<cstdlib>` `std::abort()` 依赖。契约违例（`TrapReason`）在 `consteval` 中阻断编译，在运行期统一调用宿主实现的 `extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept` 后触发硬件陷阱。在 `v1.0.0` 定型前保留重构公开 API 的自由。

---

## 30 秒速览

```cpp
// C++26 Modules:   import std; import waveduct;
// C++23 / Zephyr:  #include <waveduct/waveduct.hpp>
import std;
import waveduct;

extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept {}

using Isr50k   = waveduct::Domain<{.core = 0, .thread = 1}>;
using MainLoop = waveduct::Domain<{.core = 0, .thread = 0}>;
using DspCore1 = waveduct::Domain<{.core = 1}>;

consteval bool verify_heterogeneous_board() {
  using namespace waveduct;

  int out = 0;
  auto board = make_board<std::type_identity<Isr50k(int)>>(
      to<MainLoop, 2>() |
      when(to<DspCore1>() | then([](int x) { return x * 3; }) | to<MainLoop>(),
           yield()        | then([](int x) { return x + 2; })) |
      route([](int a, int b) { return (a > b) ? 0 : 1; },
            then([](int a, int b) { return a + b; }),
            then([](int, int) { return -1; })) |
      to<Isr50k>() |
      then([&](int cmd) { out = cmd; }));

  static_assert(sizeof(board) == decltype(board)::root_bytes);
  static_assert(decltype(board)::domain_count == 3);
  static_assert(decltype(board)::to_node_count == 5);

  // 正交签发入口点火凭证 EntryCert 与各目标域双射步进凭证 RWHeadCert：
  auto [isr_entry, isr_cert, main_cert, dsp_cert] =
      board.bind_certs<Isr50k, MainLoop, DspCore1>();
  isr_entry.admit(10); // (10 * 3) + (10 + 2) = 42

  while (main_cert.conduct() + dsp_cert.conduct() + isr_cert.conduct() > 0) {}
  return out == 42;
}

static_assert(verify_heterogeneous_board());
```

---

## 核心原语与物理保证

| 原语 / 组件 | 职责定位 | 类型与物理保证 |
| :--- | :--- | :--- |
| `Domain<Desc, LaneId>` | 硬件上下文与逻辑舱标签 | 编码 `.core`、`.thread`、可选门铃 `.notify` 及同线程 `Domain::lane<Id>` |
| `a \| b` (`chain`) | 左结合顺序复合 | `(a \| b) \| c` 与 `a \| (b \| c)` 编译期归一化为同一 C++ 类型 |
| `then(fn)` | 线性因果变换 | 严格守域；`void` 单位元消解；原样透传 `T&` 左值引用 |
| `when(b0, b1, ...)` | SESE 并联扇出-汇合超节点 | 严格守域；`const T&` 借阅；纯同步 `0 B` 状态，含切口异步 `1 B` `pending` 单波锁 |
| `route` / `match` | SESE 1-of-N 排他分流超节点 | 严格守域；同构出口校验；支持被串联 `match(subs...)` 与 `match(sel, subs...)`；同步 `0 B` / 异步 `1 B` `busy` |
| `to<Dest, Cap>()` | Kahn FIFO 切域寄存器 | 基于 `ShiftRegister`（默认 `4` 槽）；同域**零字节蒸发**；自动推导三档硬件同步策略 |
| `to<Dest, TripleBuffer>()` | 最新截面覆盖切域寄存器 | Wait-Free O(1) 三缓冲；写侧 `can_push()` 恒真斩断背压；**显式脱离 Kahn 无损语义** |
| `yield()` | 同域微步切口节点 | 非蒸发单槽 `single_thread` `ToFrame`（0 原子指令、自动静默门铃）；遵循逆拓扑优先出清律 |
| `EntryCert` / `RWHeadCert` | 正交线性能力凭证 | 零空间税 `Board`（支持 `constinit` 静态发证）；支持 `issue_entry()`、`issue_rw_head<D>()` 与双射 `bind_certs<Ds...>()` |
| `make_rw_head<Arbiter>` | 同线程多舱仲裁读写头 | 由 `Quotas<Q...>` 或 `Strides<S...>`（`CooldownArbiter`）驱动；支持子 `RWHead` 递归树状组合（`ValidRWHeadUnit`）与组内空闲配额继承 |
| `eval<Domain>(g, args...)` | 单色无切口图即时求值 | 受 `Evaluable` 概念约束（`!has_cut`）；完整支持 `constexpr` / `consteval` |
| `waveduct::zephyr` | Zephyr RTOS 宿主下半部 | 按需包含 `<waveduct/zephyr_host.hpp>`：`HostedBoard`、`SpinSharedEntry`、`SemDoorbell`、`StaticEntryRef` / `make_static_entry_ref`、`run_worker_loop` 与 `run_paced_worker_loop` |

底层无图耦合基础组件 `shift_register`（`ShiftRegister`）、`triple_buffer`（`TripleBuffer`）与 `cooldown_arbiter`（`Strides` / `Quotas`）均可独立通过 C++26 `import` 或 `<waveduct/{shift_register,triple_buffer,cooldown_arbiter}.hpp>` 单独使用。

---

## 目录结构

- [`zephyr/`](zephyr/)：原生 Zephyr RTOS 模块清单（[`module.yml`](zephyr/module.yml)）、[`Kconfig`](zephyr/Kconfig)（`CONFIG_WAVEDUCT`）与 [`CMakeLists.txt`](zephyr/CMakeLists.txt)。
- [`include/waveduct/`](include/waveduct/)：GCC 14.3+ / Clang C++23 头文件发行版（[`waveduct.hpp`](include/waveduct/waveduct.hpp)、独立基础底座及可选宿主下半部 [`zephyr_host.hpp`](include/waveduct/zephyr_host.hpp)）。
- [`src/`](src/)：C++26 Modules 母本源码（`shift_register.cppm`、`triple_buffer.cppm`、`cooldown_arbiter.cppm` 及 `waveduct` 分区 `:extra`、`:then`、`:route`、`:when`、`:to`、`:eval`、`:super`）。
- [`tests/`](tests/)：独立底座测试（[`standalone_registers_test.cpp`](tests/standalone_registers_test.cpp)）、C++26 模块全量 `consteval` + 多线程自检（[`self_test.cpp`](tests/self_test.cpp)）与 Freestanding C++23 头文件证明套件（[`headers_self_test.cpp`](tests/headers_self_test.cpp)）。
- [`examples/`](examples/)：异构 ISR/MainLoop/DSP 混合寄存器流水线（[`heterogeneous_board.cpp`](examples/heterogeneous_board.cpp)）、单核多舱 `RWHead` 冷却步幅微步调度（[`quota_micro_stepping.cpp`](examples/quota_micro_stepping.cpp)）与同核双轨节拍变速及前向 `epoch` 熔断（[`same_core_dual_track.cpp`](examples/same_core_dual_track.cpp)）。
- [`docs/concurrency-model.md`](docs/concurrency-model.md)：GALS 结构、三维正交机制、上下半部分层契约及有界 KPN vs. `TripleBuffer` 边界设计文档。
- [`docs/known-limitations.md`](docs/known-limitations.md)：严禁管道外共享可变状态、异步 SESE 单波锁与内部 `TripleBuffer` 复合边界及 `JoinSlot` 引用生命周期说明。

---

## 工具链基线与下游集成

### 路线 A：Zephyr RTOS 原生模块集成（GCC 14.3+ / Zephyr SDK 1.0+，C++23）

在工作区 `west.yml`（或 `ZEPHYR_EXTRA_MODULES`）中声明 `waveduct`：

```yaml
manifest:
  projects:
    - name: waveduct
      url: https://github.com/razortail-qzxvk/waveduct
      revision: v0.3.2
      path: modules/lib/waveduct
```

在固件 `prj.conf` 中开启 C++23 与 `CONFIG_WAVEDUCT`，按需包含 `<waveduct/waveduct.hpp>`（纯内核）或 `<waveduct/zephyr_host.hpp>`（含 Zephyr 内核适配原语）：

```ini
CONFIG_CPP=y
CONFIG_STD_CPP23=y
CONFIG_WAVEDUCT=y
```

### 路线 B：CMake C++23 Header-Only 集成（`waveduct::headers`，CMake 3.20+，GCC 14.3+ / Clang 19+）

```cmake
set(WAVEDUCT_BUILD_MODULES OFF CACHE BOOL "" FORCE)
add_subdirectory(waveduct)
target_link_libraries(your_target PRIVATE waveduct::headers)
```

### 路线 C：CMake C++26 Modules 集成（`waveduct::waveduct`，CMake 4.5+，Clang/LLVM 23+ `libc++`）

```powershell
$env:LLVM_MINGW_ROOT = "C:/path/to/llvm-mingw-ucrt-x86_64"

cmake --preset llvm-mingw-release
cmake --build --preset llvm-mingw-release
ctest --preset llvm-mingw-release
```

```cmake
# 宿主工程需启用 CMAKE_CXX_STANDARD >= 26 与 CMAKE_CXX_MODULE_STD ON
add_subdirectory(waveduct)
target_link_libraries(your_target PRIVATE waveduct::waveduct)
# 导出 `import waveduct;` 及独立底座 `import shift_register;` / `import triple_buffer;` / `import cooldown_arbiter;`
```

---

## 开源协议

本项目基于 **Apache License 2.0 with LLVM Exceptions**（SPDX 标识：`Apache-2.0 WITH LLVM-exception`）开源发布，详见 [`LICENSE`](LICENSE) 与 [`NOTICE`](NOTICE)。
