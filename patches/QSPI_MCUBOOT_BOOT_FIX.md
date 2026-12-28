# ZCU106 QSPI + MCUboot RAM_LOAD 启动移植指导手册

本手册汇总 ZynqMP ZCU106（Zephyr `zynqmp_apu/zynqmp_apu/smp`）从 QSPI dual-parallel 启动
FSBL → BL31 → MCUboot(BL33) → Zephyr 应用所需的全部修改，按 **Config、Overlay（设备树）、驱动与程序（Patch）**
三类组织。

## 0. 配置前提：启动链与地址布局

```text
FSBL + PMUFW + PL bit  -->  TF-A BL31 (OCM 0xfffea000)  -->  MCUboot BL33 (DDR 0x0, RAM_LOAD)
                        -->  app (DDR 0x10000000, 由 MCUboot 从 QSPI slot0 拷贝并跳转)
```

- 两片 QSPI NOR 以 **dual-parallel / STRIPE** 连接（共享 IO0-3，独立 CS/总线），逻辑地址与物理地址关系 `physical = logical >> 1`。
- QSPI 分区（逻辑地址，MCUboot 与 app 两侧必须一致）：

| 逻辑地址 | 大小 | 用途 |
|---|---|---|
| `0x0000000` | 32 MiB | BOOT.BIN / PDI（FSBL + PMUFW + bit + BL31 + MCUboot） |
| `0x2000000` | 12 MiB | slot0_partition（主镜像 `zephyr.signed.bin`） |
| `0x2C00000` | 12 MiB | slot1_partition（OTA 镜像） |
| `0x3C00000` | 12 MiB | littlefs（挂载 `/lfs`） |

- 关键内存地址：

| 区域 | 地址 | 说明 |
|---|---|---|
| MCUboot (BL33) | DDR `0x0` | `CONFIG_XIP=n`，FSBL 加载，RAM_LOAD 模式 |
| 应用加载/运行基址 | DDR `0x10000000` | `CONFIG_ROM_START_OFFSET=0x200`，镜像头 `0x10000000`，`b __start` 在 `0x10000200` |
| OCM retention（bootinfo） | `0xfffc0000` + `0x40` | 跨热复位保留，MCUboot↔app 共享；BL31 位于 `0xfffea000..0x100000000`，故 `0xfffc0000` 空闲 |
| QSPI MMIO | `0xff0f0000` | GQSPI 寄存器 |

---

## 1. Config

### 1.1 `sysbuild.conf`

```conf
SB_CONFIG_BOOTLOADER_MCUBOOT=y                                                   # 启用 sysbuild 构建 MCUboot 作为 BL33
SB_CONFIG_BOOT_SIGNATURE_TYPE_ECDSA_P256=y                                       # 指定镜像签名算法为 ECDSA-P256
SB_CONFIG_BOOT_SIGNATURE_KEY_FILE="/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/signing-key.pem"  # 指定签名私钥
SB_CONFIG_MCUBOOT_MODE_RAM_LOAD=y                                                # 启用 RAM_LOAD 模式：镜像从 QSPI 拷贝到 DDR 后运行，并使 imgtool 签名带 --load-addr/--ram-load
```

### 1.2 `sysbuild/mcuboot.conf`

```conf
CONFIG_PRINTK=y                           # 保留 MCUboot 启动日志输出
CONFIG_BOOT_BANNER=y                      # 打印 MCUboot banner

CONFIG_SPI=y                              # 启用 SPI 总线子系统（GQSPI 驱动前提）
CONFIG_SPI_NOR=y                          # 启用 SPI NOR 驱动，识别 QSPI flash
CONFIG_SPI_NOR_SFDP_RUNTIME=y             # 运行时解析 SFDP 获取容量/擦写参数，免去硬编码 flash 参数
CONFIG_SPI_NOR_FLASH_LAYOUT_PAGE_SIZE=4096  # 页大小 4096，与 flash 擦写块对齐
CONFIG_FLASH=y                            # 启用 flash 子系统
CONFIG_FLASH_MAP=y                        # 启用固定分区映射（slot0/slot1）
CONFIG_FLASH_PAGE_LAYOUT=y                # 启用页布局查询，MCUboot 读写镜像需要

CONFIG_XIP=n                              # MCUboot 由 FSBL 加载到 DDR 0x0 运行，无需 XIP 与 code-partition
CONFIG_MP_MAX_NUM_CPUS=1                  # MCUboot 仅 core 0 运行，从核保持未启动，交由 chain-load 后的 SMP 应用释放，避免从核/GIC 冲突

CONFIG_RETAINED_MEM=y                     # 启用 retained 内存驱动（OCM 跨热复位保留）
CONFIG_RETENTION=y                        # 启用 retention 子系统
CONFIG_BOOT_SHARE_DATA=y                  # 启用 MCUboot→app 共享数据
CONFIG_BOOT_SHARE_DATA_BOOTINFO=y         # 共享数据类型为 bootinfo（槽位/RAM_LOAD 信息）
CONFIG_BOOT_SHARE_BACKEND_RETENTION=y     # 共享数据后端使用 retention/blinfo（对应 mcuboot.overlay 的 retention0）
```

### 1.3 `modules/ota/ota.conf`（应用侧 OTA 模块）

```conf
CONFIG_RETAINED_MEM=y                          # 启用 retained 内存驱动
CONFIG_RETENTION=y                             # 启用 retention 系统
CONFIG_RETENTION_BOOTLOADER_INFO=y             # 通过 retention 输出 bootinfo（RAM_LOAD 关键依赖，见下方说明）
CONFIG_RETENTION_BOOTLOADER_INFO_TYPE_MCUBOOT=y # bootinfo 类型选 MCUboot 格式，与 MCUboot 侧一致

CONFIG_STREAM_FLASH=y                          # IMG_MANAGER 依赖的流式 flash 读写接口
CONFIG_IMG_MANAGER=y                           # 启用镜像管理（OTA 擦写/确认/标记）
CONFIG_MCUMGR_GRP_IMG=y                        # 启用 MCUmgr image 组（OTA 命令）

CONFIG_MCUMGR_GRP_IMG_VERBOSE_ERR=y            # 出错时返回 "rsn" 文字说明，便于定位 OTA 失败原因
CONFIG_MCUMGR=y                                # 启用 MCUmgr 管理框架
CONFIG_MCUMGR_GRP_OS=y                         # 启用 OS 组（重启/统计等命令）
CONFIG_MCUMGR_GRP_OS_TASKSTAT=y                # 启用任务统计子命令
CONFIG_MCUMGR_TRANSPORT_UDP=y                  # 传输层使用 UDP（MCUmgr SMP，端口 1337）
CONFIG_MCUMGR_TRANSPORT_WORKQUEUE_STACK_SIZE=16384  # "mcumgr smp" workqueue 线程栈：ARM64 处理 image upload 时 CBOR/img_mgmt/flash 调用栈大，默认 2048 会栈溢出
CONFIG_MCUMGR_TRANSPORT_UDP_STACK_SIZE=2048    # UDP SMP 监听线程栈：默认 1024 偏小，随之增大
CONFIG_NET_BUF=y                               # 网络缓冲，UDP 传输依赖
CONFIG_ZCBOR=y                                 # CBOR 编解码，MCUmgr 协议依赖
CONFIG_BASE64=y                                # Base64 编解码，MCUmgr 依赖
CONFIG_CRC=y                                   # CRC 校验，MCUmgr 依赖
CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="1.0.6"    # 与构建时 imgtool 签名版本一致，供 OTA 镜像校验
```

> 依赖说明：`IMG_MANAGER` 在 RAM_LOAD 下要求 `!MCUBOOT_BOOTLOADER_MODE_RAM_LOAD || RETENTION_BOOTLOADER_INFO_OUTPUT_FUNCTION`，
> 因此必须开启 `CONFIG_RETENTION_BOOTLOADER_INFO*`，否则 `MCUMGR_GRP_IMG` 无法编译；其后端设备树节点见 `modules/ota/ota.overlay`。

### 1.4 `prj.conf`（应用侧新增）

```conf
CONFIG_ZCBOR=y                 # CBOR 编解码，MCUmgr 协议依赖
CONFIG_MCUMGR=y                # 启用 MCUmgr 管理框架
CONFIG_MCUMGR_TRANSPORT_UDP=y  # 传输层使用 UDP（SMP over UDP 1337）
CONFIG_MCUMGR_TRANSPORT_UDP_IPV4=y  # UDP 传输启用 IPv4
CONFIG_MCUMGR_GRP_IMG=y        # 启用 image 组（OTA 命令）
CONFIG_MCUMGR_GRP_OS=y         # 启用 OS 组（重启/统计等命令）
CONFIG_IMG_MANAGER=y           # 启用镜像管理（OTA 擦写/确认）
CONFIG_MCUBOOT_BOOTUTIL_LIB=y  # 启用 MCUboot bootutil 库，供应用操作镜像槽位
```

### 1.5 其他 module 的 config 改动

```conf
# modules/axidma/axidma.conf
CONFIG_MAX_XLAT_TABLES=32      # PL MMIO 与低 DDR 区域较多，需要更多 ARM64 转换表项
```

```conf
# modules/spi_flash/spi_flash.conf（本移植沿用原有 SPI NOR / littlefs 配置）
CONFIG_SPI=y                         # 启用 SPI 总线
CONFIG_SPI_NOR=y                     # 启用 SPI NOR 驱动
CONFIG_SPI_NOR_SFDP_RUNTIME=y        # 运行时解析 SFDP
CONFIG_SPI_NOR_FLASH_LAYOUT_PAGE_SIZE=4096  # 页大小 4096
CONFIG_FLASH=y                       # 启用 flash 子系统
CONFIG_FLASH_MAP=y                   # 启用分区映射
CONFIG_FLASH_PAGE_LAYOUT=y           # 启用页布局
CONFIG_FILE_SYSTEM=y                 # 启用文件系统
CONFIG_FILE_SYSTEM_LITTLEFS=y        # 启用 littlefs（挂载 /lfs）
```

### 1.6 板级 `boards/amd/zynqmp_apu/Kconfig.defconfig`（Zephyr 树）

```kconfig
config I2C
	default y      # 板级默认启用 I2C 外设
```

### 1.7 `build.sh`

```bash
CONFIGS="${CONFIGS};modules/ota/ota.conf"       # 纳入 OTA 模块配置（原被注释）
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/ota/ota.overlay"  # 纳入 OTA 模块设备树（原被注释）

west build -b zynqmp_apu/zynqmp_apu/smp --sysbuild -p always -- ...  # 加 --sysbuild 统一构建 MCUboot + 应用
```

### 1.8 `boot.bif`

```text
[destination_cpu = a53-0, exception_level = el-3, trustzone] build/mcuboot/tfa/zynqmp/release/bl31/bl31.elf  # TF-A BL31，EL3 安全世界
[destination_cpu = a53-0, exception_level = el-2, load = 0x0] build/mcuboot/zephyr/zephyr.elf               # MCUboot BL33，加载到 DDR 0x0
```

> 签名应用镜像 `build/zcu106_sample/zephyr/zephyr.signed.bin` 不进 `BOOT.BIN`，单独烧录到 QSPI `0x2000000`。

---

## 2. Overlay（设备树）

### 2.1 `sysbuild/mcuboot.overlay`（MCUboot 侧）

```dts
&qspi {
	status = "okay";
	dual-parallel;                       /* 启用 dual-parallel 双片 STRIPE 模式，与硬件连接一致 */

	flash0: flash@0 {
		compatible = "jedec,spi-nor";
		reg = <0>;
		spi-max-frequency = <10000000>;  /* 双片并行下的稳定工作频率 */
		use-4b-addr-opcodes;             /* 使用 4 字节地址操作码，覆盖 32 MiB+ 容量 */
		use-fast-read;                   /* 使用 Fast Read，驱动据此走 Quad Fast Read 条带化读路径 */
		status = "okay";

		partitions {
			compatible = "fixed-partitions";
			#address-cells = <1>;
			#size-cells = <1>;

			slot0_partition: partition@2000000 {
				label = "image-0";
				reg = <0x2000000 0xc00000>;  /* 主镜像槽，12 MiB，避开 0x0 的 BOOT.BIN */
			};
			slot1_partition: partition@2c00000 {
				label = "image-1";
				reg = <0x2c00000 0xc00000>;  /* OTA 镜像槽，12 MiB，与 app 侧对齐 */
			};
		};
	};
};

/ {
	chosen {
		zephyr,flash-controller = &flash0;        /* 指定 flash 控制器 */
		zephyr,flash = &flash0;                   /* 指定 flash 设备 */
		zephyr,bootloader-info = &retention0;     /* bootinfo 存放在 OCM retention0，供 app 读取 */
	};

	qspi_mmio: memory@ff0f0000 {
		compatible = "zephyr,memory-region";
		reg = <0x0 0xff0f0000 0x0 0x1000>;
		zephyr,memory-region = "QSPI_MMIO";
		zephyr,memory-attr = <0x400000>;  /* ATTR_ARM64_DEVICE → MT_DEVICE_nGnRnE：MCUboot 无 mmu_config.c，须显式把 QSPI 寄存器映射为 Device 内存 */
		status = "okay";
	};

	app_load_ram: memory@10000000 {
		compatible = "zephyr,memory-region";
		reg = <0x0 0x10000000 0x0 0x10000000>;
		zephyr,memory-region = "AppLoadRam";
		zephyr,memory-attr = <0>;         /* Normal non-cacheable（MT_NORMAL_NC）：使 MCUboot 拷贝镜像直接写穿 DDR，跳转前关 D-cache 不丢脏数据 */
		status = "okay";
	};
};

&psu_ocm_ram_0_memory {
	compatible = "zephyr,memory-region", "mmio-sram", "xlnx,psu-ocm-ram-0-1.0";
	zephyr,memory-region = "RetainedMem";  /* OCM 0xfffc0000，跨热复位保留 */
	zephyr,memory-attr = <0>;
	status = "okay";

	retainedmem {
		compatible = "zephyr,retained-ram";
		status = "okay";
		#address-cells = <1>;
		#size-cells = <1>;

		retention0: retention@0 {
			compatible = "zephyr,retention";
			status = "okay";
			reg = <0x0 0x40>;              /* 保留 64 字节 bootinfo */
			prefix = [04 fa];              /* 校验魔数，区分有效保留数据 */
			checksum = <1>;                /* 启用校验和，防止读到无效 bootinfo */
		};
	};
};
```

### 2.2 `modules/spi_flash/spi_flash.overlay`（应用侧）

```dts
&qspi {
	status = "okay";
	dual-parallel;                       /* 与 MCUboot 侧一致，启用双片 STRIPE */

	flash0: flash@0 {
		compatible = "jedec,spi-nor";
		reg = <0>;
		spi-max-frequency = <10000000>;  /* 与 MCUboot 侧一致 */
		use-4b-addr-opcodes;             /* 4 字节地址操作码 */
		use-fast-read;                   /* Fast Read 条带化读路径 */
		status = "okay";

		partitions {
			compatible = "fixed-partitions";
			#address-cells = <1>;
			#size-cells = <1>;

			slot0_partition: partition@2000000 {
				label = "image-0";
				reg = <0x2000000 0xc00000>;   /* 主镜像槽，与 MCUboot 对齐 */
			};
			slot1_partition: partition@2c00000 {
				label = "image-1";
				reg = <0x2c00000 0xc00000>;   /* OTA 镜像槽，与 MCUboot 对齐 */
			};
			littlefs_partition: partition@3c00000 {
				label = "littlefs";
				reg = <0x3c00000 0xc00000>;   /* 文件系统分区，挂载 /lfs */
			};
		};
	};
};

/ {
	chosen {
		zephyr,flash-controller = &flash0;  /* 指定 flash 控制器 */
		zephyr,flash = &flash0;             /* 指定 flash 设备 */
	};

	fstab {
		compatible = "zephyr,fstab";
		lfs1: lfs1 {
			compatible = "zephyr,fstab,littlefs";
			mount-point = "/lfs";
			partition = <&littlefs_partition>;
			/* read-size / prog-size / cache-size / lookahead-size / block-cycles 为 littlefs 参数 */
		};
	};
};
```

### 2.3 `modules/axidma/axidma.overlay`（应用侧）

```dts
/ {
	app_ddr: memory@10000000 {
		compatible = "mmio-sram";
		reg = <0x0 0x10000000 0x0 0x10000000>;  /* 新增 256 MiB 应用内存区：把应用链接/加载基址移到 0x10000000，避开 MCUboot 的 0x0，防止镜像覆盖 MCUboot */
	};

	chosen {
		zephyr,sram = "/memory@10000000";  /* 由原 /memory@0 改为 /memory@10000000；cmake/mcuboot.cmake 据此自动取 --load-addr=0x10000000 */
	};
};

&amba {
	axi_dma_0: dma@a0000000 {             /* AXI DMA MMIO 节点，供 src/mmu_config.c 映射为 Device 内存 */
		compatible = "xlnx,axi-dma-1.00.a";
		reg = <0x0 0xa0000000 0x0 0x10000>;
		/* interrupts / xlnx,addrwidth / dma-channels 为 AXI DMA 硬件参数 */
		status = "okay";
	};
};
```

### 2.4 `modules/ota/ota.overlay`（应用侧）

```dts
/ {
	chosen {
		zephyr,bootloader-info = &retention0;  /* 与 sysbuild/mcuboot.overlay 指向同一块 OCM，保证读写同一份 bootinfo */
	};
};

&psu_ocm_ram_0_memory {
	compatible = "zephyr,memory-region", "mmio-sram", "xlnx,psu-ocm-ram-0-1.0";
	zephyr,memory-region = "RetainedMem";  /* 扩展板级 OCM 节点为 RetainedMem，与 MCUboot 侧一致 */
	zephyr,memory-attr = <0>;
	status = "okay";

	retainedmem {
		compatible = "zephyr,retained-ram";
		status = "okay";
		#address-cells = <1>;
		#size-cells = <1>;

		retention0: retention@0 {
			compatible = "zephyr,retention";
			status = "okay";
			reg = <0x0 0x40>;              /* 与 MCUboot 侧相同偏移/长度 */
			prefix = [04 fa];              /* 与 MCUboot 侧相同魔数 */
			checksum = <1>;                /* 启用校验和 */
		};
	};
};
```

### 2.5 `boards/amd/zynqmp_apu/zynqmp_apu.dts`（板级）

```dts
/* 由原始骨架替换为 ZCU106 SDT 导出的完整设备树（约 692 行） */
/* 提供 qspi、gem3、axi_dma、i2c、OCM、DDR 等节点，是上述各 overlay 引用的基础 */
```

### 2.6 `src/mmu_config.c`（应用侧 MMU 映射程序）

```c
#define PL_MMIO_ATTRS \
	(MT_DEVICE_nGnRnE | MT_P_RW_U_NA | MT_DEFAULT_SECURE_STATE)  /* 外设 MMIO 统一映射为强有序 Device 内存 */

static const struct arm_mmu_region extra_mmu_regions[] = {
	MMIO_DT_REGION(DMA_NODE)                          /* AXI DMA 寄存器映射为 Device 内存 */
	DT_FOREACH_STATUS_OKAY(cdns_i2c, MMIO_DT_REGION)  /* 所有 I2C 控制器映射为 Device 内存 */
	GEM_MMIO_REGIONS(GEM_NODE)                        /* GEM3 以太网寄存器 + 时钟寄存器映射为 Device 内存 */
	MMIO_DT_REGION(QSPI_NODE)                         /* QSPI 寄存器映射为 Device 内存，与 mcuboot.overlay 的 0x400000 一致 */
};
```

---

## 3. 驱动与程序（Patch）

补丁按 module 组织在 `patches/` 下，两份说明文档（本文件、`EMMC_DEBUG_RECORD.md`）位于 `patches/` 根目录。下文路径相对工程根目录。

```text
patches/
├── QSPI_MCUBOOT_BOOT_FIX.md      # 本文件：指导手册
├── EMMC_DEBUG_RECORD.md          # eMMC/SD 分区支持记录
├── arm64/          # ARM64 MMU 属性 + 链接脚本 ROM offset（Zephyr）
├── gqspi/          # GQSPI dual-parallel 驱动（Zephyr）
├── mcuboot/        # 签名标志 + chain-load 关 MMU（Zephyr + MCUboot）
├── sdhci-mmc/      # eMMC/SD 分区支持（Zephyr，与 QSPI 启动无关）
└── zcu106-sample/  # 工程内设备树/config/build.sh 汇总补丁
```

### 3.1 `gqspi/0001-zynqmp-gqspi-immediate-cmd-addr.patch`（Zephyr：`drivers/spi/spi_xlnx_zynqmp_gqspi.c`、`dts/bindings/spi/xlnx,zynqmp-qspi-1.0.yaml`）

```c
#define GQSPI_DP_BUS_CS_MASK   /* both bus + both CS（0xF000 系）：数组读写同时驱动两片 */
#define GQSPI_DP_REG_BUS_CS_MASK /* lower bus + both CS（0x7000 系）：RDID/SFDP/RDEAR 等寄存器读广播到两片 */

static void xlnx_zynqmp_gqspi_dp_fill_gen_fifo(...)  /* 每条 GenFIFO 命令写入后启动并排空，逐条发送 */
static bool xlnx_zynqmp_gqspi_dp_parse_cmd(...)      /* 将 Zephyr 3/4 字节地址操作翻译为 U-Boot 兼容的 3 字节物理地址（logical>>1），统一 Fast Read 为 0x6B Quad Fast Read，提取 EAR bank/dummy/quad/stripe */
static void xlnx_zynqmp_gqspi_dp_set_ear(...)        /* Micron 双片 EAR bank 切换（WREN/WREAR 0xC5/WRDI），3 字节寻址下选择 16 MiB bank */

/* cs_control() 用 data->dp_bus_cs，按命令动态选择 bus/CS 掩码 */
/* transceive()：短命令/地址以 GenFIFO immediate TX 逐字节发送（TX FIFO DATA_XFER 无法正确寻址 4 字节 SPI NOR 偏移） */
/* transceive()：Quad Fast Read 插入 8 个 dummy SCK 周期；quad 数据阶段设 GQSPI_SELECT_MODE_QUADSPI */
/* transceive()：数组传输按 dp_cmd.stripe 加 GQSPI_GEN_FIFO_STRIPE_MASK；寄存器/ID 纯 RX 统一加 STRIPE，RDSR 1 字节扩为 2 字节（与 U-Boot read_sr() 一致） */
/* init()：ear_bank 初始化为 0xff 强制首次设置；一次性读取 0x0/0x1000000/0x2000000/0x2c00000 校验读路径 */
```

```yaml
# dts/bindings/spi/xlnx,zynqmp-qspi-1.0.yaml
  dual-parallel:
    type: boolean
    description: ...  # 新增布尔属性，允许在 &qspi 中启用 dual-parallel，驱动据此配置双片 STRIPE 路径
```

### 3.2 `arm64/`（Zephyr）

```c
// 0001-arm64-mmu-add-device-memory-attribute.patch
// include/zephyr/dt-bindings/memory-attr/memory-attr-arm64.h
#define ATTR_ARM64_DEVICE     BIT(2)                       /* 新增 Device-nGnRnE 内存属性位 */
#define DT_MEM_ARM64_MMU_DEVICE (DT_MEM_ARM64(ATTR_ARM64_DEVICE))  /* 便捷宏，供 DT 属性使用 */

// include/zephyr/arch/arm64/arm_mmu.h
#define DT_MEM_ATTR_TO_MT(dt_attr) \
	((_DT_MEM_ARM64_ARCH_BITS(dt_attr) & ATTR_ARM64_DEVICE) ? \
		(MT_DEVICE_nGnRnE | ...) : ...)  /* 将该属性映射为 MT_DEVICE_nGnRnE，使 QSPI/GEM/DMA/I2C MMIO 可按 Device 内存映射 */
#define _DT_MEM_ARM64_SUPPORTED_MASK \
	(DT_MEM_CACHEABLE | DT_MEM_ARM64(ATTR_ARM64_CACHE_WB) | DT_MEM_ARM64(ATTR_ARM64_DEVICE))  /* 将新属性纳入支持掩码 */
```

```ld
/* 0002-arm64-linker-reserve-rom-start-offset.patch: include/zephyr/arch/arm64/scripts/linker.ld */
#include <snippets-rom-start.ld>  /* 让 CONFIG_ROM_START_OFFSET=0x200 预留 MCUboot 镜像头空间，避免镜像头与向量表重叠 */
```

### 3.3 `mcuboot/`（Zephyr + MCUboot）

```python
# 0001-imgtool-explicit-ram-load.patch (MCUboot: scripts/imgtool/image.py, main.py)
def __init__(..., ram_load=False):     # 新增 ram_load 参数，支持显式指定 RAM_LOAD
    self.ram_load = ram_load
if self.load_addr != 0 or self.ram_load:  # 满足条件即置 IMAGE_F['RAM_LOAD'](0x20)：load_addr=0 时也能置位，避免 MCUboot RAM_LOAD 拒绝镜像
    flags |= IMAGE_F['RAM_LOAD']
@click.option('--ram-load', default=False, is_flag=True, ...)  # 新增命令行开关
```

```cmake
# 0002-zephyr-mcuboot-cmake-ram-load-flag.patch (Zephyr: cmake/mcuboot.cmake)
set(imgtool_args --align 1 --ram-load --load-addr ${chosen_ram_address} ${imgtool_args})           # RAM_LOAD 签名参数增加 --ram-load，与 0001 配合
set(imgtool_args --align ${write_block_size} --ram-load --load-addr ${chosen_ram_address} ${imgtool_args})  # 同上（RAM_LOAD_WITH_REVERT 分支）
```

```c
/* 0003-mcuboot-arm64-disable-mmu-before-chainload.patch (MCUboot: boot/zephyr/main.c) */
#if defined(CONFIG_ARM64)
sys_cache_data_flush_all();   /* 跳转前刷新数据缓存（ARM64 上为空操作，一致性由 app_load_ram 的 NC 映射保证） */
/* 清 SCTLR_EL1.M(MMU) 与 SCTLR_EL1.C(D-cache)，tlbi vmalle1 + dsb/isb */
/* 满足应用 z_arm64_mm_init() 对 SCTLR_EL1.M==0 的要求，避免 MCUboot 页表/PXN 影响应用启动 */
#endif
```

### 3.4 `zcu106-sample/0001-qspi-ramload-config.patch`（工程内）

汇总第 1、2 节中工程内的 `build.sh`、`sysbuild/mcuboot.conf`、`sysbuild/mcuboot.overlay`、
`modules/spi_flash/spi_flash.overlay`、`modules/axidma/axidma.overlay` 改动（各条目理由见上文对应小节）。

### 3.5 `sdhci-mmc/0001-zynqmp-sdhci-mmc-partition-support.patch`（Zephyr，与 QSPI 启动无关）

eMMC/SDHCI 5 文件改动（`drivers/disk/mmc_subsys.c`、`drivers/sdhc/xlnx_sdhc.c/.h`、
`dts/bindings/sd/zephyr,mmc-disk.yaml`、`subsys/fs/fat_fs.c`），详见 `patches/EMMC_DEBUG_RECORD.md`，按需单独应用。

---

## 4. Patch 应用顺序

```bash
P=/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/patches

# Zephyr
cd /home/ubuntu/zephyrproject/zephyr
git apply $P/arm64/*.patch
git apply $P/gqspi/0001-zynqmp-gqspi-immediate-cmd-addr.patch
git apply $P/mcuboot/0002-zephyr-mcuboot-cmake-ram-load-flag.patch

# MCUboot
cd /home/ubuntu/zephyrproject/bootloader/mcuboot
git apply $P/mcuboot/0001-imgtool-explicit-ram-load.patch
git apply $P/mcuboot/0003-mcuboot-arm64-disable-mmu-before-chainload.patch

# 工程内
cd /home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample
git apply patches/zcu106-sample/0001-qspi-ramload-config.patch
```

## 5. 构建与烧录

```bash
cd /home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample
source env_init.sh
./build.sh
bootgen -arch zynqmp -image boot.bif -o BOOT.BIN -w    # 使用实际硬件平台 FSBL/PMUFW/bit 路径
```

以 dual-parallel 方式烧录：
1. `BOOT.BIN` → QSPI 逻辑 `0x0`
2. `build/zcu106_sample/zephyr/zephyr.signed.bin` → QSPI 逻辑 `0x2000000`

关键校验：`zephyr.signed.bin` 头 `load_addr=0x10000000`、`flags=0x20`（`IMAGE_F_RAM_LOAD`）；
启动日志应依次出现 `Image 0 RAM loading to 0x10000000 is succeeded`、`Jumping to the first image slot`，随后进入应用。

---

## 6. mcumgr 升级程序（OTA）

应用侧通过 MCUmgr SMP over UDP（端口 1337）接收新签名镜像写入 QSPI slot1，
MCUboot 在下次启动时以 RAM_LOAD 方式从槽位拷贝到 DDR `0x10000000` 运行。
当前 `sysbuild.conf` 使用 `SB_CONFIG_MCUBOOT_MODE_RAM_LOAD=y`（非 revert）：
MCUboot 通过 `find_slot_with_highest_version()` **自动选择版本号最高的槽位**启动，
因此 OTA 只需上传更高版本的镜像再复位，**不需要 `image test` / `image confirm`**（该模式下这两个命令被禁用，返回 `Error: 8` = `MGMT_ERR_ENOTSUP`）。
相关配置见 1.1、1.3、1.4 与 2.2、2.4。

### 6.1 网络与连接

板子静态 IP 由 `modules/net/net.conf` 指定为 `192.168.0.11`，peer 为 `192.168.0.12`；
主机网卡配同网段 `192.168.0.12/24`：

```bash
mcumgr conn add zcu106 type=udp connstring=192.168.0.11:1337  # 建立 UDP SMP 连接（connstring 不带 udp:// 前缀）
mcumgr -c zcu106 image list                                    # 列出槽位镜像，确认链路与当前版本
```

### 6.2 生成新签名镜像

```bash
# 在 modules/ota/ota.conf 中提高 CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION（如 "1.0.7"）
./build.sh   # 用 sysbuild.conf 指定的 signing-key.pem 重新签名，生成 build/zcu106_sample/zephyr/zephyr.signed.bin
```

> 新镜像必须与 `sysbuild.conf` 中 `SB_CONFIG_BOOT_SIGNATURE_KEY_FILE` 使用同一密钥签名，否则 MCUboot 验签失败；
> 版本号需高于当前运行版本，可给 `image upload` 加 `-u` 让客户端强制校验版本递增。

### 6.3 上传并启动新镜像（RAM_LOAD 模式）

```bash
mcumgr -c zcu106 image upload build/zcu106_sample/zephyr/zephyr.signed.bin  # 上传签名镜像到 slot1 @ 0x2c00000（版本号须高于当前 slot0）
mcumgr -c zcu106 image list                                                 # 确认 slot1 出现新版本、bootable: true
mcumgr -c zcu106 reset                                                      # 复位，MCUboot 自动选最高版本槽位，以 RAM_LOAD 载入 0x10000000 并跳转
```

> 应用启动时通过 `printk("*** ZCU106 Sample App version: %s ***\n", CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION)`（`src/main.c`）打印版本，
> 该宏与 `imgtool --version` 同源，可与 `mcumgr image list` 中的版本对照确认升级生效。
> 不要执行 `image test` / `image confirm`：在 `CONFIG_MCUBOOT_BOOTLOADER_MODE_RAM_LOAD` 下
> `img_mgmt.c` 将 `IMG_MGMT_ID_STATE` 的 `mh_write` 置为 NULL，SMP 直接返回 `MGMT_ERR_ENOTSUP`（CLI 显示 `Error: 8`）。
> 该模式无 test/confirm 状态机，MCUboot 每次启动都按版本号从两个槽位中择优载入。

### 6.4 回退与清理

```bash
mcumgr -c zcu106 image erase                                   # 擦除 slot1 中未使用的镜像，释放 OTA 槽位
# RAM_LOAD（无 revert）不支持回退：要恢复旧版本，需重新上传版本号更高的旧程序，或用编程器重烧 slot0
```

### 6.5 若需要 test / confirm 回退能力

将 `sysbuild.conf` 改为 `SB_CONFIG_MCUBOOT_MODE_RAM_LOAD_WITH_REVERT=y`（对应 `CONFIG_MCUBOOT_BOOTLOADER_MODE_RAM_LOAD_WITH_REVERT`）：
此时 `IMG_MGMT_ID_STATE.mh_write = img_mgmt_state_write`，`image test <hash>` / `image confirm` 可用，
新镜像被标记 test 后若未 confirm，重启时 MCUboot 会回退到先前确认的版本。注意该模式要求镜像有有效头与
`boot_set_next()` 后端（已配置的 OCM `retention0`），且 `cmake/mcuboot.cmake` 的 `--align` 改为 `write_block_size`。

### 6.6 RAM_LOAD 模式要点

- 上传的是带 MCUboot 镜像头与签名的 `zephyr.signed.bin`（`load_addr=0x10000000`、`flags=0x20`），不是裸 `zephyr.bin`。
- 分区与 app 侧对齐：`slot0@0x2000000`、`slot1@0x2c00000`（见 2.1、2.2）；bootinfo 通过 OCM `retention0` 传递（见 2.1、2.4）。
- OTA 依赖版本号递增：`CONFIG_MCUBOOT_BOOTLOADER_MODE_RAM_LOAD` 强制 `MCUBOOT_BOOTLOADER_NO_DOWNGRADE`，
  新镜像版本必须高于当前运行版本才会被 MCUboot 选中；可给 `image upload` 加 `-u` 让客户端校验。
- UDP 丢包时可加 `-t <秒> -r <次数>` 增大超时/重试，或 `-w 1` 减小在途窗口；`-e`（默认开启）可跳过上传前的 erase 命令。
