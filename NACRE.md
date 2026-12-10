# NACRE Modifications to Spike (`riscv-isa-sim`)

本仓库基于上游 **Spike（`riscv-isa-sim`）**（基线提交 `9c190a07`）扩展，提供 **NACRE** 架构的指令集与 MMU 黄金功能参考模型（同时支持全系统快速仿真与 FireSim/Verilator Co-Spike 逐指令比对），并内置兼容 FireSim/FireMarshal 镜像的持久化块设备插件 **`iceblk`**。

主集成仓库与唯一硬件权威规范见：[NaTiveCoCo/nacc_boom](https://github.com/NaTiveCoCo/nacc_boom)（硬件规范：`specs/hardware/a-mode-privilege-model/hw_design.md`；全栈改造索引：`docs/modifications.md`）。

---

## 1. 定位与改动概览

- **上游基线**：`riscv-isa-sim`（`9c190a07`）
- **改动规模**：共 **29 个文件**（`+1,459 / -39` 原始行），清晰划分为两大部分：
  1. **NACRE ISA / MMU 完整参考模型**（22 个文件，约 `+970` 行）：
     - **特权级与自定义 CSR**（`riscv/{csr_init.cc,csrs.cc,csrs.h,encoding.h,processor.cc,processor.h}`）：建模 hidden `A` 世界位、`asstatus`（`0x7c2`）按模式读写掩码、`as*` 独立 trap CSR（`0x5c0..0x5c6`）、`I/O Grant Window` CSR（`0x5c7..0x5c9`）、`aedeleg`/`aideleg`（`0x7c3..0x7c4`）及 `sagent`/`eagent`/`bitmap*`（`0x7d0..0x7d5`）。
     - **世界切换指令语义**（`riscv/insns/{asret.h,sret.h,mret.h,ecall.h,sfence_vma.h,csr*.h}`）：新增 `ASRET` 指令与 `AS_ECALL`（cause `24`）；在 `SRET(SPA=1)` 时强制跳往可信 `astvec` 入口并自动清零 `I/O Grant Window`；同步修复 `MIP` 读改写锁存硬件 `SEIP`（附 `riscv/mip-rmw.t.cc` 回归测试）。
     - **2-bit PFN Bitmap、Grant 与 CS-PTW 走查**（`riscv/nacc_mmu.cc`、`riscv/mmu.{cc,h}`）：实现 2-bit PFN 位图与 2 MiB summary 查表、跨世界 raw-tag TLB 缓存与 `A`-provenance 匹配、大页 4 KiB 子页重叠判权、字节级单向 `I/O Grant Window` MMU 检查，以及 CS-PTW 逐级物理区间与 raw-tag 角色校验（`07b46a95`）。
  2. **持久化块设备插件 `iceblk`**（`spikedevices/iceblk*` 及 `configure*`，约 `+480` 行）：
     - 提供兼容 FireMarshal Linux 镜像的 MMIO 块设备驱动后端与单元测试（`iceblk_image.t.cc`），使完整的 Linux 6.12 + OCI `runc` 容器工作负载能够直接在 Spike 上启动与运行。

---

## 2. 核心文件清单

| 路径 | 变更 | 说明 |
|---|---|---|
| `riscv/nacc_mmu.cc` | 新增 `+276` 行 | NACRE 物理页位图、2 MiB summary、大页子页校验、Grant 与 CS-PTW 走查核心实现 |
| `riscv/mmu.cc`, `riscv/mmu.h` | `+164` / `-` | MMU TLB `A`-provenance 匹配、raw-tag 缓存、Bare 访存与 `nacc_mmu` 挂接 |
| `riscv/csrs.{cc,h}`, `csr_init.cc`, `encoding.h` | `+294` 行 | hidden `A`、`asstatus`、`as*` trap/Grant CSR 与 bitmap CSR 注册实现 |
| `riscv/processor.{cc,h}`、`riscv/insns/{asret,sret,mret,ecall,sfence_vma,csr*}.h` | `+150` / `-` | `ASRET`、`AS_ECALL`、`SRET(SPA=1)` 可信入口、世界切换与 `MIP` 回归测试（`mip-rmw.t.cc`） |
| `spikedevices/iceblk.{cc,h}`, `iceblk_image.{cc,h,t.cc}`, `spikedevices.mk.in` | 新增 `+479` 行 | FireSim/FireMarshal 兼容的持久化 `iceblk` 块设备插件及单元测试 |

---

## 3. 查看完整 Diff 与运行

```bash
# 查看相对上游 Spike 的完整改动统计
git diff --stat 9c190a07..HEAD

# 仅查看 NACRE ISA/MMU 核心改动（不含 iceblk 插件与 configure）
git diff --stat 9c190a07..HEAD -- riscv/
```

在 `nacc_boom` 主仓中，可通过统一入口直接调用本仓库构建的 Spike 运行完整 NACRE Linux 镜像：

```bash
./run.sh --platform firemarshal:spike --image br:auto-poweroff
```

---

## 4. 分支与版本标签

- **`NACRE-porting`**（主开发分支）：完整 2-bit NACRE + 字节级 `I/O Grant Window` + CS-PTW 角色校验 + `iceblk` 插件。
- **`m-bitmap-1b`**：1-bit 硬件位图对照基线（`spike-1b` / `M-Bitmap`）参考模型分支。
- **冻结 Tag**：`paper-submission-20261209`（含 CS-PTW 校验）、`pre-csptw-u280-baseline-20261206`。
