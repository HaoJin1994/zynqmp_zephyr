# ZCU106 Zephyr Sample（QSPI + MCUboot RAM_LOAD + OTA）

ZynqMP ZCU106（Zephyr `zynqmp_apu/zynqmp_apu/smp`）应用工程：从 QSPI dual-parallel
双片 STRIPE 启动，经 FSBL → TF-A BL31 → MCUboot(BL33, RAM_LOAD) 加载 Zephyr 应用，
支持通过 MCUmgr SMP over UDP 在线升级（OTA）。

## 1. 启动链与地址布局

```text
FSBL + PMUFW + PL bit  -->  TF-A BL31 (OCM 0xfffea000)  -->  MCUboot BL33 (DDR 0x0, RAM_LOAD)
                        -->  app (DDR 0x10000000, 由 MCUboot 从 QSPI slot0 拷贝到 RAM 运行)
```

- 两片 QSPI NOR 以 **dual-parallel / STRIPE** 连接，逻辑地址与物理地址关系 `physical = logical >> 1`。
- QSPI 分区（逻辑地址，MCUboot 与应用侧必须一致）：

| 逻辑地址 | 大小 | 用途 |
|---|---|---|
| `0x0000000` | 32 MiB | BOOT.BIN / PDI（FSBL + PMUFW + bit + BL31 + MCUboot） |
| `0x2000000` | 12 MiB | slot0_partition（主镜像 `zephyr.signed.bin`） |
| `0x2C00000` | 12 MiB | slot1_partition（OTA 镜像） |
| `0x3C00000` | 12 MiB | littlefs（挂载 `/lfs`） |

- 关键内存：`app` 位于 DDR `0x10000000`（`CONFIG_ROM_START_OFFSET=0x200`），MCUboot 位于 DDR `0x0`，
  OCM retention bootinfo 位于 `0xfffc0000`（MCUboot ↔ app 共享），QSPI MMIO `0xff0f0000`。

## 2. 依赖环境

| 组件 | 说明 |
|---|---|
| Zephyr 源码 | AMD `zephyr-amd` 分支 `xlnx_rel_v2026.2` + 本项目定制改动（见 `patches/`，或配套上传的定制 zephyr 仓库） |
| 工具链 | Zephyr SDK（本工程 `env_init.sh` 指向 `/home/ubuntu/zephyrproject/zephyr`） |
| 构建工具 | `west`、`cmake`、`ninja`、`bootgen`（生成 `BOOT.BIN`） |
| OTA 客户端 | `mcumgr`（UDP SMP，端口 1337） |

> 本工程的设备树/config/patch 修改清单与作用详见 [`patches/QSPI_MCUBOOT_BOOT_FIX.md`](patches/QSPI_MCUBOOT_BOOT_FIX.md)，
> eMMC/SD 分区支持详见 [`patches/EMMC_DEBUG_RECORD.md`](patches/EMMC_DEBUG_RECORD.md)。

## 3. 目录结构

```text
.
├── src/                    # 应用源码（main.c 打印版本号、mmu_config.c、各 shell 命令）
├── include/                # 头文件
├── modules/                # 按功能组织的配置与 overlay
│   ├── axidma/             # 应用内存基址 0x10000000、AXI DMA 节点、转换表配置
│   ├── net/                # 网络/GEM/静态 IP 192.168.0.11、协议栈线程栈
│   ├── ota/                # MCUmgr OTA 依赖链、bootinfo retention、签名版本
│   ├── spi_flash/          # QSPI dual-parallel 分区、littlefs
│   ├── emmc/               # eMMC 文件系统与 shell
│   └── uart1/              # UART1 shell
├── sysbuild/               # MCUboot 侧配置 mcuboot.conf / mcuboot.overlay
├── sysbuild.conf           # 启用 MCUboot RAM_LOAD、ECDSA-P256 签名
├── prj.conf                # 应用基础配置 + MCUmgr
├── build.sh                # 汇总各模块 conf/overlay 并执行 west --sysbuild
├── boot.bif                # bootgen BIF：FSBL/PMUFW/bit/BL31/MCUboot
├── signing-key.pem         # 镜像签名私钥（与 sysbuild.conf 一致，注意保密）
└── patches/                # 按 module 组织的补丁与两份说明文档
    ├── arm64/              # ARM64 MMU Device 属性 + 链接脚本 ROM offset（Zephyr）
    ├── gqspi/              # GQSPI dual-parallel 驱动（Zephyr）
    ├── mcuboot/            # imgtool RAM_LOAD 标志 + chain-load 关 MMU（Zephyr/MCUboot）
    ├── sdhci-mmc/          # eMMC/SDHCI 分区支持（Zephyr）
    └── zcu106-sample/      # 工程内设备树/config/build.sh 汇总补丁
```

## 4. 构建与烧录

### 4.1 应用定制的 Zephyr 源码

若使用本工程配套的定制 zephyr 仓库，直接替换/检出即可；若使用原生 AMD `zephyr-amd`，
需按 [`patches/QSPI_MCUBOOT_BOOT_FIX.md`](patches/QSPI_MCUBOOT_BOOT_FIX.md) 第 4 节顺序应用补丁。

### 4.2 构建

```bash
cd /home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample
source env_init.sh
./build.sh
bootgen -arch zynqmp -image boot.bif -o BOOT.BIN -w   # 替换为实际 FSBL/PMUFW/bit 路径
```

产物：
- `BOOT.BIN`：FSBL + PMUFW + PL bit + BL31 + MCUboot
- `build/zcu106_sample/zephyr/zephyr.signed.bin`：签名后的应用镜像

### 4.3 烧录（dual-parallel 方式）

1. `BOOT.BIN` → QSPI 逻辑 `0x0`
2. `build/zcu106_sample/zephyr/zephyr.signed.bin` → QSPI 逻辑 `0x2000000`

启动成功日志特征：
```text
I: Image 0 RAM loading to 0x10000000 is succeeded.
I: Jumping to the first image slot
*** ZCU106 Sample App version: <version> ***
```

## 5. 在线升级（MCUmgr OTA）

板子静态 IP `192.168.0.11`（`modules/net/net.conf`），主机配同网段 `192.168.0.12/24`，SMP over UDP 端口 1337。

```bash
mcumgr conn add zcu106 type=udp connstring=192.168.0.11:1337
mcumgr -c zcu106 image list
# 修改 modules/ota/ota.conf 中 CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION 提高版本后 ./build.sh
mcumgr -c zcu106 image upload build/zcu106_sample/zephyr/zephyr.signed.bin
mcumgr -c zcu106 reset
```

> 当前为 `SB_CONFIG_MCUBOOT_MODE_RAM_LOAD=y`（非 revert）：MCUboot 每次自动选择版本号最高的槽位载入 RAM，
> **不需要** `image test` / `image confirm`（该模式下会被禁用并返回 `Error: 8`）。
> 若需要 test/confirm 回退能力，改用 `SB_CONFIG_MCUBOOT_MODE_RAM_LOAD_WITH_REVERT=y`。
> 应用启动打印的版本来自 `CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION`，与 `mcumgr image list` 一致，可据此确认升级生效。

## 6. 常见问题

- **栈溢出 `ZEPHYR FATAL ERROR 2: Stack overflow`**：ARM64 栈帧较大，已调大以下线程栈
  - `mcumgr smp` workqueue：`CONFIG_MCUMGR_TRANSPORT_WORKQUEUE_STACK_SIZE=16384`（`modules/ota/ota.conf`）
  - UDP SMP 监听线程：`CONFIG_MCUMGR_TRANSPORT_UDP_STACK_SIZE=2048`
  - 网络 RX/TX 线程 `rx_q[0]`：`CONFIG_NET_RX_STACK_SIZE=16384`、`CONFIG_NET_TX_STACK_SIZE=8192`（`modules/net/net.conf`）
  - 若仍溢出，可开启 `CONFIG_THREAD_STACK_INFO` 后通过 shell 查看各线程栈使用率再针对性调大。
- **`image test` 返回 `Error: 8`**：RAM_LOAD 模式不支持 test/confirm，直接 `image upload` + `reset` 即可（见第 5 节）。
