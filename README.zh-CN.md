# waveduct

[English](README.md) | **简体中文**

[![CI](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml/badge.svg)](https://github.com/razortail-qzxvk/waveduct/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/github/1499178868.svg)](https://doi.org/10.5281/zenodo.25315247)
[![License](https://img.shields.io/badge/License-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)
[![Standard](https://img.shields.io/badge/C%2B%2B-26%20Modules-00599C.svg)](#工具链基线与构建)

`waveduct` 是一个纯 C++26 Modules 并发原语库：它将**单入口单出口（SESE）因果数据流图**在编译期直接物化为零堆分配、内存地址恒定的**“静态软件电路板”**，并配套栈上定长波前跑道（`frontier`），以支持软实时限额步进与单随机种子确定性混沌仿真。

本项目受 WG21 P2300（`std::execution`）提案启发，但服务于截然不同的工程约束域。主流通用异步/并发框架面向服务器、HPC 与 GPU 集群，必须承担动态分发、异常传播与运行期取消令牌等机制以解决其特定场景的问题；而 `waveduct` 专注于工业控制与高可靠嵌入式软件——在这里，最坏执行时间（WCET）、零动态内存分配、静态可预测拓扑，以及“宿主机混沌确定性仿真 $\leftrightarrow$ 裸机目标板零开销运行”的工具链同构性，优先于运行期动态通用性。

---

## 工程契约与非目标声明（Engineering Contracts & Non-Goals）

为换取编译期与指令周期级的确定性，`waveduct` 设立以下严明的工程边界：

- **由真实工业控制需求驱动演进**：项目演进服务于实际的裸机高频控制、RTOS 与异构多核工程场景，不作为大而全的通用社区特性许愿池。
- **静态拓扑契约**：计算图拓扑在编译期通过正向串联（`chain` / `|`）与反向物化（`materialize`）焊死，刻意不支持运行期动态增删或重连节点。
- **驻留与波次契约**：物化后的状态帧（`when_frame`、`route_frame`）显式禁用拷贝与移动，借助 C++17 强制拷贝消除直接原地锚定于栈或静态存储区。物化电路板遵循严格的**单波次在途不变量**（当前波次完全排空前，禁止重入推入下一波数据）；封口源节点（`admit`）为一次性移动语义，常驻跨拍复用须物化悬空开路拓扑（`unbound` 入口）并按拍调用 `push(board, args...)` 喂入载荷。
- **并发与并行边界**：核心原语聚焦“单核零开销深度优先穿透 + 协作式确定性波前交错”，默认**不含任何原子指令与锁开销**；跨线程、中断/DMA（ISR）与异构核（AMP）通信必须通过显式定义的物理边界节点接入，绝不在核心图内混入隐式同步税。
- **异常、安全陷阱与工具链假设**：顺应高可靠嵌入式/工控工程惯例（通常开启 `-fno-exceptions` 与 `-fno-rtti`），核心状态帧不提供异常栈回滚兜底，且彻底剔除 `<cstdlib>` `std::abort()` 依赖。契约违例（`trap_reason`）在 `consteval` 求值中直接触发编译期诊断；在运行期先调用强制由宿主/固件显式提供的 `extern "C" void waveduct_trap_hook(waveduct::trap_reason) noexcept` 安全停机钩子，再执行硬件陷阱指令 `__builtin_trap()`。明确采用前沿同构工具链基线：**CMake 4.5+**、**Clang/LLVM 23+ C++26 Modules** 与 **`import std;`**（宿主机 `llvm-mingw-ucrt-x86_64` 与高端嵌入式 ATfE 23.1 + `llvm-libc` 环境高度同构）。
- **`v1.0` 前 API 重构自由**：在架构完成裸机、RTOS 与异构核三类现场的完整实战闭环并正式发布 `v1.0.0` 之前，保留为追求模型纯粹性而随时重构公开 API 的全部自由。

---

## 30 秒速览

```cpp
import std;
import waveduct;

// 运行期链接强制要求的板级安全故障钩子
extern "C" void waveduct_trap_hook(waveduct::trap_reason) noexcept {}

consteval bool verify_circuit() {
  using namespace waveduct;

  // 原生 1-to-N-to-1 菱形 SESE 电路：支持 Move-only 载荷无损借阅与协作式波前挂起点
  auto make_circuit = [] {
    return admit(std::make_unique<int>(10)) |
           when(yield() | then([](const std::unique_ptr<int>& p) { return std::make_unique<int>(*p * 2); }),
                yield() | then([](const std::unique_ptr<int>& p) { return *p + 12; })) |
           route([](const std::unique_ptr<int>& a, int b) { return (*a + b >= 30) ? 0 : 1; },
                 then([](std::unique_ptr<int> a, int b) { return *a + b + 10; }),
                 then([](std::unique_ptr<int> a, int b) { return *a + b; }));
  };

  // 编译期精确推导全图波前容量峰值 W_max：when 求和 (1 + 1 = 2)，route 取最大 max(2)
  static_assert(max_frontier_v<decltype(make_circuit())> == 2);

  // (1) 无宿主直接求值：`yield()` 在编译期零字节彻底蒸发，直接深度优先穿透
  if (eval(make_circuit()) != 42) return false;

  // (2) 种子波前交错求值：在栈上定长跑道上做比特级可复现的混沌交错仿真
  return eval(make_circuit(), seed_policy{2026}) == 42;
}

static_assert(verify_circuit());
```

---

## 核心原语与物理指标

| 原语 / 组件 | 职责定位 | 类型与内存保证 |
| :--- | :--- | :--- |
| `a \| b` (`chain`) | 顺序态射复合 | 悬空开路子图满足结合律 `(a \| b) \| c == a \| (b \| c)` |
| `then(fn)` | 线性因果变换 | `void` 返回值自动作单位元消解；保留左值引用 `T&` 单指针零拷贝穿透；`[[no_unique_address]]` 零空成员膨胀 |
| `when(b0, b1, ...)` | SESE 并联扇出-汇合超节点 | 统一 1-to-N-to-1 菱形广播（`const T&` 帧内锚定借阅，零 `shared_ptr`）与多源合流；$W_{\max} = \sum W_i$ |
| `route(sel, b0, ...)` | SESE 1-of-N 排他分流超节点 | 选择器只读借阅 + Move-only 所有权直传；编译期强制同构出口校验；$W_{\max} = \max W_i$ |
| `yield()` | 波前协作让出节点 | 无宿主物化时**编译期零字节蒸发**；绑定 `frontier` 时内联 `yield_slot`（`T&` 坍缩为单指针驻留，内置 `4 * sizeof(void*)` 值载荷熔断器） |
| `frontier_for<G...>` | 编译期定长栈上波前跑道 | `std::array<frontier_task, W_max>`（0 堆分配）；支持 `step_n`、`step_phase`、`drain` 及 `fifo` / `lifo` / SplitMix64 `seed_policy` |
| `admit` / `commit` / `eval` | 宿主 $\leftrightarrow$ 数据流边界 | 全链路支持 `constexpr` / `consteval` 编译期形式化静态自检 |

---

## 目录结构

- [`src/`](src/)：纯 C++26 模块接口（`waveduct`）及各分区（`:core`、`:frontier`、`:endpoints`、`:then`、`:when`、`:route`、`:yield`）。
- [`tests/self_test.cpp`](tests/self_test.cpp)：`consteval` 编译期静态证明套件与运行期自检（覆盖 ASan/UBSan 与 `-fno-exceptions` 构建）。
- [`examples/`](examples/)：单随机种子确定性波前交错轨迹演示（[`seed_interleaving.cpp`](examples/seed_interleaving.cpp)）与常驻开路电路板软实时限额步进演示（[`reusable_board.cpp`](examples/reusable_board.cpp)）。
- [`docs/concurrency-model.md`](docs/concurrency-model.md)：关于顺序/因果双模型边界、编译期对偶建图及波前步进机制的英文设计文档。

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
```

---

## 开源协议

本项目基于 **Apache License 2.0 with LLVM Exceptions**（SPDX 标识：`Apache-2.0 WITH LLVM-exception`）开源发布，详见 [`LICENSE`](LICENSE) 与 [`NOTICE`](NOTICE)。
