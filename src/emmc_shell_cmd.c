/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/disk_access.h>
#include <zephyr/sys/printk.h>
#include <stdio.h>
#include <string.h>

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(emmcfs));

#define EMMC_MOUNT_POINT "/EMMC:"
#define MAX_PATH_LEN     128
#define IO_BUF_SIZE      128

static bool emmc_mounted;
static char emmc_cwd[MAX_PATH_LEN] = EMMC_MOUNT_POINT;

static void build_path(const struct shell *sh, const char *in, char *out, size_t out_size)
{
	if (in == NULL || in[0] == '\0') {
		snprintf(out, out_size, "%s", emmc_cwd);
	} else if (in[0] == '/') {
		snprintf(out, out_size, "%s", in);
	} else if (strcmp(emmc_cwd, EMMC_MOUNT_POINT) == 0) {
		snprintf(out, out_size, "%s/%s", EMMC_MOUNT_POINT, in);
	} else {
		snprintf(out, out_size, "%s/%s", emmc_cwd, in);
	}

	ARG_UNUSED(sh);
}

static int cmd_emmc_cd(const struct shell *sh, size_t argc, char **argv)
{
	char path[MAX_PATH_LEN];
	struct fs_dirent entry;
	int err;

	if (argc < 2) {
		snprintf(emmc_cwd, sizeof(emmc_cwd), "%s", EMMC_MOUNT_POINT);
		return 0;
	}

	if (strcmp(argv[1], "..") == 0) {
		char *prev = strrchr(emmc_cwd, '/');

		if (prev == NULL || prev == emmc_cwd) {
			snprintf(emmc_cwd, sizeof(emmc_cwd), "%s", EMMC_MOUNT_POINT);
		} else {
			*prev = '\0';
		}
		return 0;
	}

	build_path(sh, argv[1], path, sizeof(path));
	err = fs_stat(path, &entry);
	if (err != 0) {
		shell_error(sh, "%s doesn't exist (err %d)", path, err);
		return -ENOENT;
	}
	if (entry.type != FS_DIR_ENTRY_DIR) {
		shell_error(sh, "%s is not a directory", path);
		return -ENOTDIR;
	}

	snprintf(emmc_cwd, sizeof(emmc_cwd), "%s", path);
	return 0;
}

static int cmd_emmc_ls(const struct shell *sh, size_t argc, char **argv)
{
	char path[MAX_PATH_LEN];
	struct fs_dir_t dir;
	struct fs_dirent entry;
	int err;

	build_path(sh, argc > 1 ? argv[1] : NULL, path, sizeof(path));

	fs_dir_t_init(&dir);
	err = fs_opendir(&dir, path);
	if (err != 0) {
		shell_error(sh, "Unable to open %s (err %d)", path, err);
		return -EIO;
	}

	while (1) {
		err = fs_readdir(&dir, &entry);
		if (err != 0 || entry.name[0] == '\0') {
			break;
		}
		shell_print(sh, "%8zu %s%s", entry.size, entry.name,
			    (entry.type == FS_DIR_ENTRY_DIR) ? "/" : "");
	}
	fs_closedir(&dir);

	if (err != 0) {
		shell_error(sh, "Unable to read directory (err %d)", err);
		return -EIO;
	}
	return 0;
}

static int cmd_emmc_cat(const struct shell *sh, size_t argc, char **argv)
{
	char path[MAX_PATH_LEN];
	uint8_t buf[IO_BUF_SIZE];
	struct fs_file_t file;
	ssize_t read;
	int err;

	build_path(sh, argv[1], path, sizeof(path));

	fs_file_t_init(&file);
	err = fs_open(&file, path, FS_O_READ);
	if (err != 0) {
		shell_error(sh, "Unable to open %s (err %d)", path, err);
		return -EIO;
	}

	while ((read = fs_read(&file, buf, sizeof(buf))) > 0) {
		for (ssize_t i = 0; i < read; i++) {
			shell_fprintf(sh, SHELL_NORMAL, "%c", buf[i]);
		}
	}
	fs_close(&file);

	if (read < 0) {
		shell_error(sh, "Unable to read %s (err %zd)", path, read);
		return -EIO;
	}
	shell_fprintf(sh, SHELL_NORMAL, "\n");
	return 0;
}

static int cmd_emmc_echo(const struct shell *sh, size_t argc, char **argv)
{
	char path[MAX_PATH_LEN];
	struct fs_dirent entry;
	struct fs_file_t file;
	int err;

	build_path(sh, argv[1], path, sizeof(path));

	/* Overwrite semantics: remove existing file first (ext2 has no truncate).
	 * Check existence first, otherwise fs_unlink() logs -ENOENT on new files.
	 */
	if (fs_stat(path, &entry) == 0) {
		(void)fs_unlink(path);
	}

	fs_file_t_init(&file);
	err = fs_open(&file, path, FS_O_CREATE | FS_O_WRITE);
	if (err != 0) {
		shell_error(sh, "Unable to create %s (err %d)", path, err);
		return -EIO;
	}

	for (size_t i = 2; i < argc; i++) {
		const char *text = argv[i];
		size_t len = strlen(text);
		ssize_t written = fs_write(&file, text, len);

		if (written != (ssize_t)len) {
			shell_error(sh, "Unable to write %s (err %zd)", path, written);
			fs_close(&file);
			return -EIO;
		}
		if (i + 1 < argc) {
			written = fs_write(&file, " ", 1);
			if (written != 1) {
				shell_error(sh, "Unable to write %s (err %zd)", path, written);
				fs_close(&file);
				return -EIO;
			}
		}
	}
	(void)fs_write(&file, "\n", 1);

	err = fs_close(&file);
	if (err != 0) {
		shell_error(sh, "Unable to close %s (err %d)", path, err);
		return -EIO;
	}
	return 0;
}

static int cmd_emmc_mkdir(const struct shell *sh, size_t argc, char **argv)
{
	char path[MAX_PATH_LEN];
	int err;

	ARG_UNUSED(argc);
	build_path(sh, argv[1], path, sizeof(path));

	err = fs_mkdir(path);
	if (err != 0) {
		shell_error(sh, "Unable to create directory %s (err %d)", path, err);
		return -EIO;
	}
	return 0;
}

static int cmd_emmc_rm(const struct shell *sh, size_t argc, char **argv)
{
	char path[MAX_PATH_LEN];
	int err;

	ARG_UNUSED(argc);
	build_path(sh, argv[1], path, sizeof(path));

	err = fs_unlink(path);
	if (err != 0) {
		shell_error(sh, "Unable to remove %s (err %d)", path, err);
		return -EIO;
	}
	return 0;
}

static int cmd_emmc_mount(const struct shell *sh, size_t argc, char **argv)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(emmcfs));
	int err;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	/* FATFS f_mount() does not call disk_access_init(); do it explicitly so
	 * sd_init() runs, and trace each step to pinpoint any stall.
	 */
	printk("[emmc] step1: disk_access_init(\"EMMC\")\n");
	err = disk_access_init("EMMC");
	printk("[emmc] step2: disk_access_init ret=%d\n", err);
	if (err != 0) {
		shell_error(sh, "Unable to init disk EMMC (err %d)", err);
		return -EIO;
	}

	printk("[emmc] step3: fs_mount(%s)\n", mp->mnt_point);
	err = fs_mount(mp);
	printk("[emmc] step4: fs_mount ret=%d\n", err);
	if (err != 0) {
		shell_error(sh, "Unable to mount %s (err %d)", mp->mnt_point, err);
		return -EIO;
	}
	emmc_mounted = true;
	shell_print(sh, "Mounted %s", mp->mnt_point);
	return 0;
}

static int cmd_emmc_rwtest(const struct shell *sh, size_t argc, char **argv)
{
	static __aligned(CONFIG_SDHC_BUFFER_ALIGNMENT) uint8_t wbuf[512];
	static __aligned(CONFIG_SDHC_BUFFER_ALIGNMENT) uint8_t rbuf[512];
	const uint32_t sector = 1000;
	uint32_t sector_count = 0;
	uint32_t sector_size = 0;
	int err;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	err = disk_access_init("EMMC");
	printk("[rwtest] disk_access_init ret=%d\n", err);
	if (err != 0) {
		return -EIO;
	}
	err = disk_access_ioctl("EMMC", DISK_IOCTL_GET_SECTOR_COUNT, &sector_count);
	err |= disk_access_ioctl("EMMC", DISK_IOCTL_GET_SECTOR_SIZE, &sector_size);
	printk("[rwtest] sector_count=%u sector_size=%u (ioctl ret=%d)\n",
	       sector_count, sector_size, err);

	for (size_t i = 0; i < sizeof(wbuf); i++) {
		wbuf[i] = (uint8_t)(i ^ 0x5A);
	}
	memset(rbuf, 0, sizeof(rbuf));

	printk("[rwtest] write sector %u\n", sector);
	err = disk_access_write("EMMC", wbuf, sector, 1);
	printk("[rwtest] write ret=%d\n", err);
	if (err != 0) {
		return -EIO;
	}

	printk("[rwtest] read sector %u\n", sector);
	err = disk_access_read("EMMC", rbuf, sector, 1);
	printk("[rwtest] read ret=%d\n", err);
	if (err != 0) {
		return -EIO;
	}

	if (memcmp(wbuf, rbuf, sizeof(wbuf)) != 0) {
		shell_error(sh, "DATA MISMATCH!");
		for (size_t i = 0; i < 16; i++) {
			printk("[rwtest] %02zu: w=0x%02x r=0x%02x\n", i, wbuf[i], rbuf[i]);
		}
		return -EIO;
	}
	shell_print(sh, "RW OK (sector %u, %zu bytes)", sector, sizeof(wbuf));
	return 0;
}

static int cmd_emmc_format(const struct shell *sh, size_t argc, char **argv)
{
	static __aligned(CONFIG_SDHC_BUFFER_ALIGNMENT) uint8_t zero[512];
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(emmcfs));
	int err;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	err = disk_access_init("EMMC");
	if (err != 0) {
		shell_error(sh, "Unable to init disk EMMC (err %d)", err);
		return -EIO;
	}

	/* Clear BPB so FATFS sees FR_NO_FILESYSTEM and runs f_mkfs() over the
	 * limited (12 MiB) disk view.
	 */
	memset(zero, 0, sizeof(zero));
	err = disk_access_write("EMMC", zero, 0, 1);
	if (err != 0) {
		shell_error(sh, "Unable to clear sector 0 (err %d)", err);
		return -EIO;
	}

	/* Only unmount if currently mounted, otherwise fs_unmount() logs
	 * "fs not mounted (mp == ...)".
	 */
	if (emmc_mounted) {
		(void)fs_unmount(mp);
		emmc_mounted = false;
	}
	err = fs_mount(mp);
	if (err != 0) {
		shell_error(sh, "Unable to format/mount %s (err %d)", mp->mnt_point, err);
		return -EIO;
	}
	emmc_mounted = true;
	snprintf(emmc_cwd, sizeof(emmc_cwd), "%s", EMMC_MOUNT_POINT);
	shell_print(sh, "Formatted and mounted %s", mp->mnt_point);
	return 0;
}

static int cmd_emmc_pwd(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	shell_print(sh, "%s", emmc_cwd);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_emmc,
	SHELL_CMD_ARG(format, NULL, "Format (12 MiB) and mount: emmc format", cmd_emmc_format, 1, 0),
	SHELL_CMD_ARG(rwtest, NULL, "Raw disk write/read test: emmc rwtest", cmd_emmc_rwtest, 1, 0),
	SHELL_CMD_ARG(mount, NULL, "Mount eMMC filesystem: emmc mount", cmd_emmc_mount, 1, 0),
	SHELL_CMD_ARG(cd, NULL, "Change directory: emmc cd [path]", cmd_emmc_cd, 1, 1),
	SHELL_CMD_ARG(pwd, NULL, "Print current directory: emmc pwd", cmd_emmc_pwd, 1, 0),
	SHELL_CMD_ARG(ls, NULL, "List directory: emmc ls [path]", cmd_emmc_ls, 1, 1),
	SHELL_CMD_ARG(cat, NULL, "Print file: emmc cat <file>", cmd_emmc_cat, 2, 0),
	SHELL_CMD_ARG(echo, NULL, "Write text to file: emmc echo <file> <text...>",
		      cmd_emmc_echo, 3, 0),
	SHELL_CMD_ARG(mkdir, NULL, "Create directory: emmc mkdir <dir>", cmd_emmc_mkdir, 2, 0),
	SHELL_CMD_ARG(rm, NULL, "Remove file/dir: emmc rm <path>", cmd_emmc_rm, 2, 0),
	SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(emmc, &sub_emmc, "eMMC FAT filesystem commands", NULL);
