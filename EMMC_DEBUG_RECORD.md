# ZynqMP / ZCU106 eMMC 调试记录

## 1. 目标与环境

在 ZCU106（ZynqMP APU，Zephyr `zynqmp_apu/zynqmp_apu/smp`）上通过 **SDHCI1（`0xff170000`）** 挂载 SD/eMMC 卡上的 FATFS 分区，提供 shell 读写命令。

- 上游 Zephyr：`/home/ubuntu/zephyrproject/zephyr`；应用工程：`/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample`
- 应用侧：`modules/emmc/emmc.conf`、`modules/emmc/emmc.overlay`、`src/emmc_shell_cmd.c`
- 上游驱动 patch：`patches/0001-zynqmp-sdhci-mmc-partition-support.patch`（5 个文件）

Zephyr 无专用 ZynqMP SDHCI 驱动，复用 Versal 的 `xlnx,versal-8.9a`（`drivers/sdhc/xlnx_sdhc.c`）。两者在 MMIO 总线宽度、DMA 格式、UHS 时钟上存在硬件差异，因此需修改驱动。

---

## 2. 上游驱动修改（核心）

### 2.1 64-bit MMIO 拆分为两次 32-bit 访问

**现象**：初始化阶段访问 SDHCI 寄存器时 CPU 挂死。

**原理**：SDHCI 规范中 `capabilities`（`0x40`）、`max_current_cap`（`0x48`）是 64-bit 寄存器，Versal 驱动直接用 `uint64_t` 解引用，编译为 64-bit MMIO 读。ZynqMP 的 SDHCI1 挂在 32-bit APB/AXI 桥后，该桥不能拆分 64-bit 总线事务，导致总线挂起。按 SDHCI 规范，这两个 64-bit 寄存器本质是两个连续的 32-bit 寄存器，拆成两次 32-bit 读写即可，语义完全等价。

**修改**（`drivers/sdhc/xlnx_sdhc.c`）：

```c
#define XLNX_SDHC_READ64(reg_ptr) \
	((uint64_t)sys_read32((uintptr_t)(reg_ptr)) | \
	 ((uint64_t)sys_read32((uintptr_t)(reg_ptr) + 4) << 32))

#define XLNX_SDHC_WRITE64(reg_ptr, val) \
	do { \
		sys_write32((uint32_t)(val), (uintptr_t)(reg_ptr)); \
		sys_write32((uint32_t)((val) >> 32), (uintptr_t)(reg_ptr) + 4); \
	} while (false)
```

`xlnx_sdhc_host_props()` 中改用 `XLNX_SDHC_READ64(&reg->capabilities)` 和 `XLNX_SDHC_READ64(&reg->max_current_cap)`。

### 2.2 32-bit ADMA2（解决 mount `-19`）

**现象**：`E: fs mount error (-19)`。`translate_error()` 将 `FR_NO_FILESYSTEM` / `FR_INVALID_DRIVE` / `FR_NOT_ENABLED` 统一映射为 `-ENODEV(-19)`，说明 FATFS 没能从卡上读出有效 BPB，需向下排查 DMA 数据通路。

**原理**：ADMA2 描述符由 `host_ctrl1[4:3]` 选择，两种格式不兼容：

| DMA 模式 | `host_ctrl1[4:3]` | 常量 | 描述符长度 | `address` 字段 |
|---|---|---|---|---|
| 64-bit ADMA2 | `0b11` | `XLNX_SDHC_ADMA2_64 = 0x18` | 12 字节 | 64-bit |
| 32-bit ADMA2 | `0b10` | `XLNX_SDHC_ADMA2_32 = 0x10` | 8 字节 | 32-bit |

ZynqMP UG1085 要求 **32-bit ADMA2**，而 Versal 驱动默认配置为 64-bit。主机按 8 字节步长读取描述符、且 `adma_sys_addr` 只接受 32-bit 地址，与驱动的 12 字节描述符布局不符，DMA 传输拿到错误数据，卡上的 BPB 读不出来。

**修改**（`drivers/sdhc/xlnx_sdhc.h` + `xlnx_sdhc.c`）：

```c
/* xlnx_sdhc.h */
#define XLNX_SDHC_ADMA2_32		0x10U

/* xlnx_sdhc.c: 描述符改为 8 字节 */
typedef struct {
	uint16_t attribute;
	uint16_t length;
-	uint64_t address;
+	uint32_t address;
} __packed adma2_descriptor;

/* xlnx_sdhc_setup_adma(): 32-bit 写 adma_sys_addr */
-	reg->adma_sys_addr = ((uintptr_t)&(dev_data->adma2_descrtbl[0]) & ~(uintptr_t)0x0);
+	sys_write32((uint32_t)(uintptr_t)&(dev_data->adma2_descrtbl[0]),
+		    (uintptr_t)&reg->adma_sys_addr);

/* xlnx_sdhc_host_reset(): 选择 32-bit ADMA2 */
-	reg->host_ctrl1 = XLNX_SDHC_ADMA2_64;
+	reg->host_ctrl1 = XLNX_SDHC_ADMA2_32;
```

### 2.3 限制时钟与电压（规避 UHS-I/1.8V 数据损坏）

**现象**：`rwtest` 命令通道正常（`disk_access_init`、卡识别、`GET_SECTOR_COUNT` 均成功），但读写数据全 0：`DATA MISMATCH! w=0x5a r=0x00`。这是典型的"命令通、数据不通"——高速采样错误。

**原理**：卡支持 UHS-I（208 MHz / 1.8V 信令），但 ZynqMP SDIO1 参考时钟为 `187481262` Hz（约 187.5 MHz），且 Zephyr 的 Versal 驱动未实现 UHS 所需的 tap-delay / PHY 校准。协商到 UHS 模式后无法稳定采样数据。因此把主机能力限制在默认速度（25 MHz / 3.3V），并关闭 UHS 协议栈协商。

**修改**（`drivers/sdhc/xlnx_sdhc.c` 的 `xlnx_sdhc_host_props()`）：

```c
-	const uint64_t cap = reg->capabilities;
-	const uint64_t current = reg->max_current_cap;
+	const uint64_t cap = XLNX_SDHC_READ64(&reg->capabilities);
+	const uint64_t current = XLNX_SDHC_READ64(&reg->max_current_cap);

-	props->f_max = SD_CLOCK_208MHZ;
+	props->f_max = SD_CLOCK_25MHZ;
...
-	props->host_caps.vol_180_support = XLNX_SDHC_GET_HOST_PROP_BIT(cap,
-			XLNX_SDHC_1P8_VOL_SUPPORT);
+	props->host_caps.vol_180_support = 0;
```

配套 `emmc.conf`：`CONFIG_SD_UHS_PROTOCOL=n`（`CONFIG_SDHC_SUPPORTS_UHS` 是 Kconfig select 派生项，不可在 conf 中直接赋值）。

### 2.4 Devicetree 分区支持（改动最大）

**背景**：Flash 分区只需改 DTS，是因为 `flashdisk.c` 已支持 `partition: phandle`（`zephyr,flash-disk.yaml` 定义了该属性）。而 `zephyr,mmc-disk` 绑定原本没有 `partition`，`mmc_subsys.c` 把整张卡暴露给 `disk_access`，无法在设备树中指定文件系统偏移与大小。为实现"只挂载 12 MiB 且可在 DTS 灵活调整"，补齐了这一机制。

**设计**：`mmc` 子节点新增可选 `partition` phandle，指向一个 `fixed-partitions` 分区，`reg = <offset size>` 单位为字节（卡扇区 512 B）。SDK 侧解析分区得到 `start_sector` / `sector_count`，磁盘读写和扇区数查询都基于这个逻辑视图。

**修改一：绑定**（`dts/bindings/sd/zephyr,mmc-disk.yaml`）

```yaml
  partition:
    type: phandle
    description: |
      Optional fixed partition (offset/size in bytes) that defines the region
      of the card exposed through this disk interface. If omitted, the whole
      card is exposed. Allows placing the filesystem at any offset/size from
      the devicetree.
```

**修改二：磁盘驱动**（`drivers/disk/mmc_subsys.c`）

`mmc_config` 增加分区字段，并新增 `mmc_sector_count()` 计算可见扇区数（`sector_count == 0` 表示从 `start_sector` 到卡尾）：

```c
struct mmc_config {
	const struct device *host_controller;
	uint8_t bus_width;
	uint32_t start_sector;
	uint32_t sector_count; /* 0 means whole card */
};

static uint32_t mmc_sector_count(const struct sd_card *card, const struct mmc_config *cfg)
{
	uint32_t avail = (card->block_count > cfg->start_sector) ?
		(card->block_count - cfg->start_sector) : 0U;

	if (cfg->sector_count == 0U || cfg->sector_count > avail) {
		return avail;
	}
	return cfg->sector_count;
}
```

- `disk_mmc_access_read/write()`：先做边界检查 `sector + count > mmc_sector_count(...)` 返回 `-EINVAL`，再把磁盘逻辑扇区映射为卡物理扇区 `cfg->start_sector + sector`；
- `DISK_IOCTL_GET_SECTOR_COUNT`：返回分区扇区数，FATFS 的 `f_mkfs()` 因此只在分区范围内建文件系统，不会覆盖卡上其他分区；
- 设备树宏把字节偏移/大小换算为扇区：

```c
#define MMC_HAS_PARTITION(n) DT_INST_NODE_HAS_PROP(n, partition)
#define MMC_PARTITION(n) DT_PHANDLE_BY_IDX(DT_DRV_INST(n), partition, 0)
#define MMC_START_SECTOR(n) \
	COND_CODE_1(MMC_HAS_PARTITION(n), (DT_REG_ADDR(MMC_PARTITION(n)) / 512), (0U))
#define MMC_SECTOR_COUNT(n) \
	COND_CODE_1(MMC_HAS_PARTITION(n), (DT_REG_SIZE(MMC_PARTITION(n)) / 512), (0U))
```

**修改三：设备树**（`emmc.overlay`）

`fixed-partitions` 必须放在顶层 `/card_partitions`，不能放在 `mmc` 子节点下——后者会让 `partition = <&emmc_part>` 与 `mmc` 节点形成 phandle 循环依赖，编译报 `_ORD -1` / `pasting "dts_ord_" and "-"`。

```dts
card_partitions {
	compatible = "fixed-partitions";
	#address-cells = <2>;
	#size-cells = <2>;

	emmc_part: partition@0 {
		label = "emmc-fat";
		reg = <0x0 0x0 0x0 0xC00000>;  /* 12 MiB */
	};
};
```

生成的 `mmc_config_0`：`start_sector = 0`，`sector_count = 0x6000 = 24576`（12 MiB）。改 `reg` 即可调整文件系统位置与大小，无需改代码或 conf。

### 2.5 `fatfs_stat()` 支持挂载点根目录

**现象**：`fs cd /EMMC:` 报 `/EMMC: doesn't exist`。

**原理**：`fs cd` 调用 `fs_stat("/EMMC:")` → `fatfs_stat()` → `f_stat("EMMC:")`。ELM FatFs 的 `get_ldnumber()` 把 `"EMMC:"` 当卷 ID 剥掉后路径为空，`follow_path()` 标记 `NS_NONAME`，`f_stat()` 对 `NS_NONAME` 返回 `FR_INVALID_NAME` → `-ENOENT`。而 littlefs/ext2 用 `fs_impl_strip_prefix()` 得到 `"/"`，能正常 stat 根目录。

**修改**（`subsys/fs/fat_fs.c`，`fatfs_stat()`）：对挂载点根特判并直接返回目录项：

```c
	const char *rel = path + mountp->mountp_len;
	...
	if (rel[0] == '\0' || (rel[0] == '/' && rel[1] == '\0')) {
		entry->type = FS_DIR_ENTRY_DIR;
		entry->name[0] = '\0';
		entry->size = 0;
		return 0;
	}
```

---

## 3. 应用侧配置

**`modules/emmc/emmc.conf`**（关键项）：

```conf
CONFIG_SDMMC_STACK=y          # 卡识别为 SDHC，必须开启
CONFIG_MMC_STACK=y
CONFIG_MMC_SUBSYS=y
CONFIG_DISK_DRIVER_MMC=y
CONFIG_FAT_FILESYSTEM_ELM=y
CONFIG_FS_FATFS_MOUNT_MKFS=y
CONFIG_FS_FATFS_LFN=y         # 保留文件名大小写，否则 8.3 SFN 全大写
CONFIG_SD_OCR_RETRY_COUNT=1000
CONFIG_SD_CMD_TIMEOUT=200     # ACMD41 busy 位清除较慢
CONFIG_SD_UHS_PROTOCOL=n      # 关闭 UHS / 1.8V
```

初始化超时根因：`sd_command_init()` 依次探测 SDIO/SDMMC/MMC，OCR 忙导致全部失败，最终返回 `-ENOTSUP(-134)`；真正的根因日志是前面的 `Card never left busy state`（`-ETIMEDOUT`）。已移除所有 `*_LOG_LEVEL_DBG=y` 消除 `Unaligned buffer access` / `READ: Sector` 刷屏（来自 `subsys/sd/sd_ops.c`，ext2 走同一 SD 栈同样会打印）。

**`modules/emmc/emmc.overlay`**：`sdhci_ref_clk = 187481262` Hz；`power-delay-ms = <100>`；`fstab` 挂载点 `/EMMC:`（须与 `disk-name = "EMMC"` 匹配）；`partition = <&emmc_part>`。

**`src/emmc_shell_cmd.c`**：`emmc mount / cd / pwd / ls / cat / echo / mkdir / rm / rwtest / format`。维护 `emmc_cwd`（初始 `/EMMC:`）与 `emmc_mounted` 标志；`rwtest` 对齐 512B 缓冲、先 `disk_access_init()` 再对扇区 1000 写读比对；`format` 清扇区 0 BPB 后重新 `fs_mount()` 触发 `f_mkfs()`。

---

## 4. 使用要点

- **路径**：`emmc` 自带命令基于 `emmc_cwd`，相对路径自动归属 `/EMMC:`；标准 `fs` shell 的 `cwd` 初始为 `/`，需 `fs cd /EMMC:`（依赖 2.5 补丁）或用绝对路径。
- **写文本**：用 `emmc echo <file> "text"`。`fs write` 把每个参数当十六进制字节值（`strtol(...,16)`），写文本需拆成空格分隔的 ASCII 十六进制码；长数字串会溢出为单字节 `0xFF`，`fs cat` 显示 `▒`。
- **大小写**：FATFS 查找大小写不敏感；开启 LFN 后按创建时的大小写显示。
- **命令名**：无全局 `cat`，用 `emmc cat` 或 `fs cat`。

---

## 5. 验证与 Patch 维护

```sh
uart:~$ emmc mount
[emmc] step1: disk_access_init("EMMC")
[emmc] step2: disk_access_init ret=0
[emmc] step3: fs_mount(/EMMC:)
[emmc] step4: fs_mount ret=0
Mounted /EMMC:
uart:~$ emmc echo test1.txt "124235435"
uart:~$ emmc cat test1.txt
124235435
uart:~$ emmc rwtest
RW OK (sector 1000, 512 bytes)
```

上游 5 个文件的改动已导出为 `patches/0001-zynqmp-sdhci-mmc-partition-support.patch`（含 `drivers/disk/mmc_subsys.c`、`drivers/sdhc/xlnx_sdhc.c`、`drivers/sdhc/xlnx_sdhc.h`、`dts/bindings/sd/zephyr,mmc-disk.yaml`、`subsys/fs/fat_fs.c`）：

```bash
cd /home/ubuntu/zephyrproject/zephyr
git apply /home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/patches/0001-zynqmp-sdhci-mmc-partition-support.patch
# 回滚：git apply -R <同一路径>
```

patch 不含上游树原有的 `boards/amd/*`、`samples/*` 等无关改动；应用侧配置随工程维护。
