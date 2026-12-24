# waveduct

[English](README.md) | **简体中文**

[![CI](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml/badge.svg)](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/github/1499178868.svg)](https://doi.org/10.5281/zenodo.25315247)
[![License](https://img.shields.io/badge/License-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)
[![Standard](https://img.shields.io/badge/C%2B%2B-26%20Modules-00599C.svg)](#工具链基线与构建)

`waveduct` 是一个纯 C++26 Modules 并发原语库：它将**带执行域类型的单入口单出口（SESE）因果数据流图**在编译期直接物化为零堆分配、内存地址恒定的**“静态软件电路板”**（`Board`），并配套按硬件拓扑自动分级推导的无锁寄存器底座（`ShiftRegister`、`TripleBuffer`）、线性读写头执掌凭证（`RWHeadCert`）与同线程多舱配额协作器（`RWHead`）。

本项目受 WG21 P2300（`std::execution`）启发，但服务于截然不同的工程约束域：高频裸机控制、RTOS 固件与异构多核（AMP/SMP）嵌入式软件——在这里，最坏执行时间（WCET）、零动态内存分配、精确可控的同步屏障税，以及编译期 `consteval` 跨核混沌模型检验，优先于运行期动态通用性。

> **分支说明**：主线 `master` 承载 `v0.2+` 三维域类型化 `Board` 架构；早期单核 `frontier` 波前跑道完结版内核（支持跨 `when`/`yield` 非平凡析构载荷）已归档于 [`v0.1`](https://github.com/razortail-qzxvk/waveduct/tree/v0.1) 分支（`v0.1.2`）。

---

## 工程契约与非目标声明（Engineering Contracts & Non-Goals）

为换取编译期与指令周期级的确定性，`waveduct` 设立以下严明的工程边界：

- **由真实工业控制需求驱动演进**：项目演进服务于实际的裸机高频控制、RTOS 与异构多核工程场景，不作为大而全的通用社区特性许愿池。
- **静态拓扑与 SESE 域守恒契约**：计算图拓扑与执行域管道（`std::type_identity<Domain(Args...)>`）在编译期焊死。`then`、`route` 与 `when` 严格遵守 SESE 域守恒；**全语言唯 `to` 原语允许切域**，不支持运行期动态增删或重连节点。
- **零移动原地驻留与分级硬件同步**：`Board`、`WhenFrame`、`RouteFrame`、`ShiftRegister` 与 `TripleBuffer` 均禁用拷贝与移动，依赖 C++17 强制拷贝消除直接原地定址。纯单色同步子图具备**零原子指令与零状态字节**快路径；跨域 `to` 自动按源/目拓扑编译期推导 `single_thread`（普通读写）、`same_core`（`relaxed` + `atomic_signal_fence`，零硬件总线屏障）或 `cross_core`（`acquire`/`release` + `128B` 缓存行防伪共享隔离）。
- **Kahn 严格背压平面与最新值覆盖采样平面**：`to<Dest, Cap>()`（`ShiftRegister`）配合 `LocalReady` 探针与异步 SESE 1 字节单波锁构成无损保序的 Kahn 确定性网络；`to<Dest, TripleBuffer>()` 则显式脱离 Kahn 模型，以淘汰未消费旧值为代价提供写侧 Wait-Free 零背压最新截面投递（专用于快写远快于慢读场景）。
- **异常、强制安全陷阱与工具链基线**：面向 `-fno-exceptions` 与 `-fno-rtti` 嵌入式惯例，彻底剔除 `<cstdlib>` `std::abort()` 依赖。契约违例（`TrapReason`）在 `consteval` 中直接触发编译期报错；在运行期先调用强制由宿主/固件显式实现的 `extern "C" void waveduct_trap_hook(waveduct::TrapReason) noexcept` 安全停机钩子，再执行 `__builtin_trap()`。基线要求：**CMake 4.5+**、**Clang/LLVM 23+ C++26 Modules** 与 **`import std;`**。
- **`v1.0` 前 API 重构自由**：在架构完成裸机、RTOS 与异构核三类现场完整实战闭环并发布 `v1.0.0` 之前，保留为追求模型纯粹性而随时重构公开 API 的全部自由。

---

## 30 秒速览

```cpp
import std;
import waveduct;

// 运行期链接强制要求的板级故障钩子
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

  // 编译期静态核算参与域数量与物化切口寄存器数量
  static_assert(decltype(board)::domain_count == 3);
  static_assert(decltype(board)::to_node_count == 5);

  // 双射签发各域专属 Move-only 读写头凭证
  auto [isr_cert, main_cert, dsp_cert] = board.bind_certs<Isr50k, MainLoop, DspCore1>();
  isr_cert.admit(10); // (10 * 3) + (10 + 2) = 42

  while (main_cert.conduct() + dsp_cert.conduct() + isr_cert.conduct() > 0) {}
  return out == 42;
}

static_assert(verify_heterogeneous_board());
```

---

## 核心原语与物理指标

| 原语 / 组件 | 职责定位 | 类型与物理保证 |
| :--- | :--- | :--- |
| `Domain<Desc, LaneId>` | 硬件上下文与逻辑舱标签 | 编码 `.core`、`.thread`、可选门铃 `.notify` 及同线程 `Domain::lane<Id>` |
| `a \| b` (`chain`) | 左结合顺序态射复合 | `(a \| b) \| c` 与 `a \| (b \| c)` 归一化为严格相同的 C++ 类型 |
| `then(fn)` | 线性因果变换 | 严格守域；`void` 单位元消解；保留 `T&` 左值引用 |
| `when(b0, b1, ...)` | SESE 并联扇出-汇合超节点 | 严格守域；`const T&` 借阅；纯同步 `0 B` 状态，含切口异步 `1 B` `pending` 单波锁 |
| `route` / `match` | SESE 1-of-N 排他分流超节点 | 严格守域；强制同构出口校验；`match` 原生解包 `std::variant`；同步 `0 B` / 异步 `1 B` `busy` |
| `to<Dest, Cap>()` | Kahn 弹性 FIFO 切域寄存器 | 基于 `ShiftRegister`（默认 `4` 槽）；同域**编译期零字节蒸发**；自动推导三档同步策略 |
| `to<Dest, TripleBuffer>()` | 最新截面覆盖切域寄存器 | Wait-Free O(1) 三缓冲；写侧 `can_push()` 恒真斩断背压；**显式脱离 Kahn 无损语义** |
| `yield()` | 同域微步切口节点 | 非蒸发单槽 `single_thread` `ToFrame`（0 原子指令）；天然遵循逆拓扑出清律 |
| `make_board` / `RWHeadCert` | 静态母板与双射线性凭证 | 编译期后序 DAG DFS `Uri` 寻址；`bind_certs<Ds...>()` 鸽巢双射校验与权限裁剪 |
| `make_rw_head<Quotas...>` | 同线程多舱配额读写头 | 编译期精确 LCM 步长推导；跨同线程非入口舱保工推进，慢舱平局优先 |
| `eval<Domain>(g, args...)` | 单色无切口图直接求值 | 静态限制于无切口图（`!has_cut`）；支持 `constexpr` / `consteval` 求值 |

底层硬件寄存器模块 `shift_register`（`ShiftRegister`）与 `triple_buffer`（`TripleBuffer`）保持零计算图耦合，既随 `import waveduct;` 自动导出，也可在下游工程中**单独导入使用**（`import shift_register;` / `import triple_buffer;`）。

---

## 目录结构

- [`src/`](src/)：可独立导入的寄存器底座（[`shift_register.cppm`](src/shift_register.cppm)、[`triple_buffer.cppm`](src/triple_buffer.cppm)）与 `waveduct` 模块分区（`:extra`、`:then`、`:route`、`:when`、`:to`、`:eval`、`:super`）。
- [`tests/`](tests/)：独立寄存器导入自检（[`standalone_registers_test.cpp`](tests/standalone_registers_test.cpp)）与全链路 `consteval` 跨核混沌检验 + 运行期多线程自检（[`self_test.cpp`](tests/self_test.cpp)）。
- [`examples/`](examples/)：异构 ISR/MainLoop/DSP 门铃混合寄存器流水线（[`heterogeneous_board.cpp`](examples/heterogeneous_board.cpp)）与单核多舱 `RWHead` 微步配额调度演示（[`quota_micro_stepping.cpp`](examples/quota_micro_stepping.cpp)）。
- [`docs/concurrency-model.md`](docs/concurrency-model.md)：节点维/线程维/超级维架构原理、三档同步策略推导及 Kahn 确定性网络与 `TripleBuffer` 边界的英文设计文档。
- [`docs/known-limitations.md`](docs/known-limitations.md)：关于严禁“私拉电线”（跨段耦合共享对象）、惰性 `Board` 与主动 `RWHead` 脉冲衔接雏形、以及跨 `JoinSlot` 引用生命周期与平凡析构约束的已知局限说明。

---

## 工具链基线与构建

### 环境要求
- **CMake** `>= 4.5`（原生支持 `CMAKE_CXX_MODULE_STD`）
- **Ninja** `>= 1.11`
- **Clang / LLVM** `>= 23` 且配备 `libc++` 标准库模块（例如 Windows 下的 [`llvm-mingw`](https://github.com/mstorsjo/llvm-mingw) UCRT x86_64、上游 LLVM 23+，或嵌入式交叉工具链 ATfE 23.1）

### 构建与自检（以 Windows `llvm-mingw` 预设为例）

```powershell
$env:LLVM_MINGW_ROOT = "C:/path/to/llvm-mingw-ucrt-x86_64"

cmake --preset llvm-mingw-release
cmake --build --preset llvm-mingw-release
ctest --preset llvm-mingw-release
```

[`CMakePresets.json`](CMakePresets.json) 同时内置了 `llvm-mingw-asan`（ASan + UBSan 动态消毒检查）与 `llvm-mingw-no-exceptions`（`-fno-exceptions -fno-rtti` 验证）预设；若 `clang++` 已在系统 `PATH` 中，也可直接使用平台无关的 `release`、`asan` 与 `freestanding-flags` 预设。

### 下游 CMake 集成

```cmake
# 宿主工程需启用 CMAKE_CXX_STANDARD >= 26 与 CMAKE_CXX_MODULE_STD ON
add_subdirectory(waveduct)
target_link_libraries(your_target PRIVATE waveduct::waveduct)
# 可按需 `import waveduct;` 或单独 `import shift_register;` / `import triple_buffer;`
```

---

## 开源协议

本项目基于 **Apache License 2.0 with LLVM Exceptions**（SPDX 标识：`Apache-2.0 WITH LLVM-exception`）开源发布，详见 [`LICENSE`](LICENSE) 与 [`NOTICE`](NOTICE)。
