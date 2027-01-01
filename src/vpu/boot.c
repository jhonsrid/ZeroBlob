// SPDX-License-Identifier: GPL-2.0-only
#include "boot.h"
#include "arm.h"
#include "cache.h"
#include "config.h"
#include "fat.h"
#include "hw.h"
#include "led.h"
#include "sd.h"
#include "sdram.h"
#include "tree.h"

#define MB              (1u << 20)
#define RAM_MB          (RAM_SIZE / MB)
#define DEFAULT_GPU_MB  16u                 /* Broadcom's is 64, for things that we don't do */
#define LEAST_GPU_MB    16u
#define LEAST_ARM_MB    64u
#define LEAST_TOTAL_MB  128u

/* Text files go here while they're read, before anything else is loaded. */
#define TEXT_ADDRESS    (32 * MB)
#define TEXT_SPACE      (64u << 10)
#define TEXT_FILES      16u
/* At the top of the ARM's RAM: arm.c's LAST_PAGE, and under it the device tree. */
#define TOP_SPACE       (64u << 10)
#define PAGE            4096u

#define DEVICE_TREE     "bcm2708-rpi-zero.dtb"
#define OTHER_TREE      "bcm2835-rpi-zero.dtb"   /* what the same is called in the original Linux */
#define MOST_PATH       256u

struct boot boot;
const char *boot_config_name = "config.txt";
static bool has_config;
static uint32_t text_files;
static uint32_t files_end;                  /* where files have to end: TOP_SPACE, or more */

/* --- text --- */

static uint32_t text_length(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

static bool starts_with(const char *s, const char *start)
{
    while (*start)
        if (*s++ != *start++)
            return false;
    return true;
}

/* Add the start of some text to a path. False if there's no room. */
static bool append(char path[MOST_PATH], const char *text, uint32_t length)
{
    uint32_t n = text_length(path);
    if (n + length >= MOST_PATH)
        return false;
    for (uint32_t i = 0; i < length; i++)
        path[n + i] = text[i];
    path[n + length] = 0;
    return true;
}

/* How much of the text is before a space, or `also`. */
static uint32_t word_length(const char *s, char also)
{
    uint32_t n = 0;
    while (s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != also)
        n++;
    return n;
}

/* --- settings --- */

const char *boot_text_file(const char *name, uint32_t *length)
{
    if (text_files == TEXT_FILES)
        return 0;
    char *to = arm_memory(TEXT_ADDRESS + text_files * TEXT_SPACE);
    *length = fat_load(name, (uint32_t *)to, TEXT_SPACE);
    if (!*length)
        return 0;
    text_files++;
    return to;
}

static uint32_t limit(int32_t v, uint32_t low, uint32_t high)
{
    return v < (int32_t)low ? low : v > (int32_t)high ? high : (uint32_t)v;
}

static void divide_memory(void)
{
    uint32_t total = RAM_MB, gpu = (RAM_SIZE - ARM_RAM_DEFAULT) / MB;
    if (has_config) {
        total = limit(config_number("total_mem", RAM_MB), LEAST_TOTAL_MB, RAM_MB);
        int32_t wanted = config_number("gpu_mem_512", config_number("gpu_mem", DEFAULT_GPU_MB));
        gpu = limit(wanted, LEAST_GPU_MB, total - LEAST_ARM_MB);
    }
    boot.arm_size = (total - gpu) * MB;
    boot.gpu_start = RAM_SIZE - gpu * MB;
    fw_log("boot: %u MB for the ARM, %u for the GPU\n", (unsigned)(total - gpu), (unsigned)gpu);
}

void boot_configure(const struct config_board *board)
{
    uint32_t length = 0;
    struct fat_file file;
    text_files = 0;
    const char *text = fat_open(boot_config_name, &file) ? boot_text_file(boot_config_name, &length) : 0;
    has_config = text != 0;
    config_parse(text ? text : "", length, board);
    divide_memory();
}

bool boot_has_config(void) { return has_config; }

/* --- files --- */

static const char *prefix = "";

/* Where one of the OS's files is: after os_prefix, unless it starts with a "/". */
static bool os_path(char path[MOST_PATH], const char *name, uint32_t length)
{
    path[0] = 0;
    return (*name == '/' || append(path, prefix, text_length(prefix))) &&
           append(path, name, length);
}

static bool find(const char *name, uint32_t length, struct fat_file *file)
{
    char path[MOST_PATH];
    if (os_path(path, name, length) && fat_open(path, file))
        return true;
    fw_log("boot: no %s\n", path);
    return false;
}

static const char *kernel_name(void)
{
    const char *name = config_text("kernel");
    return name && *name ? name : "kernel.img";
}

/* Without device_tree: whichever of the two names is there, after the prefix. */
static const char *usual_tree(void)
{
    char path[MOST_PATH];
    struct fat_file file;
    return os_path(path, DEVICE_TREE, sizeof DEVICE_TREE - 1) && fat_open(path, &file) ?
           DEVICE_TREE : OTHER_TREE;
}

/* os_prefix only counts if there's a kernel and device tree there. */
static void choose_prefix(void)
{
    const char *wanted = config_text("os_prefix");
    if (!wanted && config_number("upstream_kernel", 0))
        wanted = "upstream/";
    prefix = "";
    if (!wanted || !*wanted)
        return;
    const char *kernel = kernel_name(), *tree = config_text("device_tree");
    struct fat_file file;
    prefix = wanted;
    if (!tree)
        tree = usual_tree();
    if (!find(kernel, word_length(kernel, 0), &file) ||
        (*tree && !find(tree, word_length(tree, 0), &file))) {
        fw_log("boot: so os_prefix=%s is ignored\n", wanted);
        prefix = "";
    }
}

static void load_command_line(void)
{
    const char *name = config_text("cmdline");
    if (!name || !*name)
        name = "cmdline.txt";
    char path[MOST_PATH];
    uint32_t length;
    const char *text = 0;
    text_files = 0;                         /* config.txt has been read, so there's room again */
    if (os_path(path, name, word_length(name, 0)))
        text = boot_text_file(path, &length);
    uint32_t n = 0;
    if (text)
        for (; n < length && n < COMMAND_LINE - 1 && text[n] && text[n] != '\n' && text[n] != '\r'; n++)
            boot.command_line[n] = text[n];
    boot.command_line[n] = 0;
}

/* Load a file, below `end`. Reading is in whole blocks, so there has to be room for those. */
static uint32_t load(const struct fat_file *file, uint32_t address, uint32_t end)
{
    if (address & 3 || address >= end) {
        fw_log("boot: can't load anything at %08x\n", (unsigned)address);
        return 0;
    }
    return fat_read(file, arm_memory(address), (end - address) & ~(SD_BLOCK - 1));
}

/* Overlays are shared between prefixes, unless there's a README with them. */
static bool overlay_path(char path[MOST_PATH])
{
    const char *name = config_text("overlay_prefix");
    if (!name)
        name = "overlays/";
    struct fat_file file;
    if (os_path(path, name, text_length(name)) && append(path, "README", 6) && fat_open(path, &file)) {
        path[text_length(path) - 6] = 0;
        return true;
    }
    path[0] = 0;
    return append(path, name, text_length(name));
}

/* Before anything else is loaded, since it needs some of the same RAM to work in. */
static bool load_tree(void)
{
    files_end = boot.arm_size - TOP_SPACE;
    const char *name = config_text("device_tree");
    char path[MOST_PATH], overlays[MOST_PATH];
    struct fat_file file;
    if (name && !*name)
        return true;
    if (!name)
        name = usual_tree();
    if (!os_path(path, name, word_length(name, 0)) || !fat_open(path, &file) || !overlay_path(overlays)) {
        fw_log("boot: no device tree\n");
        return true;
    }
    uint32_t room = tree_build(path, overlays);
    if (room && room + PAGE <= boot.arm_size / 4) {
        boot.tree = (boot.arm_size - PAGE - room) & ~(PAGE - 1);
        if (files_end > boot.tree)
            files_end = boot.tree;
        tree_put(boot.tree, room);
        boot.tree_size = room;
    }
    return cache_flush();
}

/* device_tree_address, now that it's known what else is where. */
static void finish_tree(void)
{
    if (!boot.tree)
        return;
    if (boot.initrd_size && !tree_initrd(boot.tree, boot.initrd, boot.initrd + boot.initrd_size))
        fw_log("boot: can't tell the kernel about the initramfs\n");
    uint32_t to = (uint32_t)config_number("device_tree_address", 0);
    uint32_t end = (uint32_t)config_number("device_tree_end", 0);
    if (!to)
        return;
    if (!end || end > files_end)
        end = files_end;
    bool free = !(to & 7) && to >= PAGE && to < end && boot.tree_size <= end - to &&
                (to >= boot.kernel + boot.kernel_size || to + boot.tree_size <= boot.kernel) &&
                (to >= boot.initrd + boot.initrd_size || to + boot.tree_size <= boot.initrd);
    if (!free) {
        fw_log("boot: there's no room for the device tree at %08x\n", (unsigned)to);
        return;
    }
    const uint32_t *from = arm_memory(boot.tree);
    volatile uint32_t *copy = arm_memory(to);
    for (uint32_t i = 0; i < (boot.tree_size + 3) / 4; i++)
        copy[i] = from[i];
    boot.tree = to;
}

static bool load_kernel(void)
{
    struct fat_file file;
    const char *name = kernel_name();
    if (!find(name, word_length(name, 0), &file))
        return false;
    uint32_t address = config_number("kernel_old", 0) ? 0 : KERNEL_ADDRESS;
    address = (uint32_t)config_number("kernel_address", (int32_t)address);
    boot.kernel_size = load(&file, address, files_end);
    boot.kernel = address;
    fw_log("boot: %s, %u bytes at %08x\n", name, (unsigned)boot.kernel_size, (unsigned)address);
    return boot.kernel_size;
}

/* What auto_initramfs means: "kernel8.img" has "initramfs8". */
static bool matching_initramfs(char name[MOST_PATH])
{
    static const char kernel[] = "kernel";
    const char *from = kernel_name();
    uint32_t length = word_length(from, 0), base = 0, end = length;
    for (uint32_t i = 0; i < length; i++)
        if (from[i] == '/')
            base = i + 1;
    if (!starts_with(from + base, kernel))
        return false;
    for (uint32_t i = base; i < length; i++)
        if (from[i] == '.')
            end = i;
    uint32_t rest = base + sizeof kernel - 1;
    name[0] = 0;
    return append(name, from, base) && append(name, "initramfs", 9) &&
           append(name, from + rest, end - rest);
}

/* One or more files, separated by commas, one after another in RAM. The kernel wants each to start
 * at a multiple of 4, with zeros before it. */
static void load_initramfs(void)
{
    char name[MOST_PATH];
    const char *files = config_text("initramfs"), *where;
    if (files && *files) {
        where = files + word_length(files, 0);
        while (*where == ' ' || *where == '\t')
            where++;
    } else {
        files = config_text("ramfsfile");
        where = config_text("ramfsaddr");
    }
    if (!files || !*files) {
        struct fat_file file;
        char path[MOST_PATH];
        if (!config_number("auto_initramfs", 0) || !matching_initramfs(name) ||
            !os_path(path, name, text_length(name)) || !fat_open(path, &file))
            return;                         /* it's only wanted if it's there */
        files = name;
        where = 0;
    }

    uint32_t total = 0;
    for (const char *f = files;; f++) {
        struct fat_file file;
        uint32_t length = word_length(f, ',');
        if (!length || !find(f, length, &file) || file.size > RAM_SIZE)
            return;
        total += (file.size + 3) & ~3u;
        if (total > RAM_SIZE)
            return;
        f += length;
        if (*f != ',')
            break;
    }

    /* "followkernel", or 0, is anywhere after it: at the top, out of the way when it unpacks. */
    const uint32_t end = files_end;
    int32_t address = 0;
    if (!where || !config_parse_number(&where, &address) || !address) {
        if (total + PAGE > end) {
            fw_log("boot: the initramfs is too big\n");
            return;
        }
        address = (int32_t)((end - total - SD_BLOCK) & ~(PAGE - 1));
    }
    uint32_t start = (uint32_t)address, at = start;
    if (start < boot.kernel + boot.kernel_size && start + total > boot.kernel) {
        fw_log("boot: there's no room for the initramfs at %08x\n", (unsigned)start);
        return;
    }
    for (const char *f = files;; f++) {
        struct fat_file file;
        uint32_t length = word_length(f, ',');
        uint32_t size = find(f, length, &file) ? load(&file, at, end) : 0;
        if (!size)
            return;
        for (at += size; at & 3; at++)
            *(volatile uint8_t *)arm_memory(at) = 0;
        f += length;
        if (*f != ',')
            break;
    }
    boot.initrd = start;
    boot.initrd_size = at - start;
    fw_log("boot: initramfs, %u bytes at %08x\n", (unsigned)boot.initrd_size, (unsigned)start);
}

static void load_stub(void)
{
    const char *name = config_text("armstub");
    struct fat_file file;
    if (!name || !*name || !find(name, word_length(name, 0), &file))
        return;
    if (boot.kernel < ((file.size + SD_BLOCK - 1) & ~(SD_BLOCK - 1))) {
        fw_log("boot: the ARM stub would be on top of the kernel\n");
        return;
    }
    boot.stub = load(&file, 0, boot.kernel) != 0;
}

bool boot_load(void)
{
    boot.initrd = boot.initrd_size = boot.tree = boot.tree_size = 0;
    boot.stub = false;
    boot.tags = !config_number("disable_commandline_tags", 0);
    choose_prefix();
    load_command_line();
    if (!load_tree())
        fail(FAIL_CACHE);
    if (!load_kernel())
        return false;
    load_initramfs();
    load_stub();
    finish_tree();
    return true;
}
