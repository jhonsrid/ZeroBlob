// SPDX-License-Identifier: GPL-2.0-only
/*
 * https://www.raspberrypi.com/documentation/computers/configuration.html#device-trees-overlays-and-parameters
 * The hard part, overlays and their parameters, is Raspberry Pi's own code: src/third_party/dtoverlay.
 * This is what goes around it, as their dtmerge.c does, and then what their firmware adds.
 */
#include <stdio.h>
#include <string.h>
#include <libfdt.h>
#include <dtoverlay.h>
#include "tree.h"
#include "boot.h"
#include "chip.h"
#include "config.h"
#include "display.h"
#include "fat.h"
#include "heap.h"
#include "hw.h"
#include "sd.h"
#include "sdram.h"

#define MOST_TREE       (256u << 10)
#define MOST_GROWTH     (128u << 10)        /* of an overlay, while it's being applied */
#define MOST_NAME       128u
#define LATER           1024u               /* room for tree_initrd's changes, and tree_screen's */
#define PM_RSTS         0x7E100020

static DTBLOB_T *tree;
static void *spare;                         /* the tree as it was, in case an overlay fails */

static void log_line(dtoverlay_logging_type_t type, const char *fmt, va_list a)
{
    char line[200];
    vsnprintf(line, sizeof line, fmt, a);
    fw_log("tree: %s%s\n", type == DTOVERLAY_ERROR ? "error: " : "", line);
}

/* Load a whole file. *room is how much was set aside for it: its size, and more. */
static void *load(const char *path, uint32_t more, uint32_t *size, uint32_t *room)
{
    struct fat_file file;
    if (!fat_open(path, &file) || !file.size || file.size > MOST_TREE)
        return 0;
    *room = ((file.size + SD_BLOCK - 1) & ~(SD_BLOCK - 1)) + more;
    void *to = malloc(*room);
    *size = to ? fat_read(&file, to, *room & ~(SD_BLOCK - 1)) : 0;
    return *size ? to : 0;
}

/* All of it is inside what was loaded: fdt_check_header only looks at the header itself. */
static DTBLOB_T *import(void *data, uint32_t size, uint32_t room)
{
    if (size < sizeof(struct fdt_header) || fdt_check_header(data) || fdt_totalsize(data) > size)
        return 0;
    return dtoverlay_import_fdt(data, (int)room);
}

/* --- overlays and parameters --- */

/* "name=value", or "name" for "name=true": the overlay's, or if it has none by that name, the
 * tree's. */
static void apply_param(DTBLOB_T *overlay, char *param)
{
    char *value = param + strcspn(param, "=");
    if (*value)
        *value++ = 0;
    else
        value = "true";
    DTBLOB_T *in = overlay;
    int length = 0, wrong;
    const char *data = in ? dtoverlay_find_override(in, param, &length) : 0;
    if (!data) {
        in = tree;
        data = dtoverlay_find_override(in, param, &length);
    }
    if (!data)
        fw_log("tree: there's no parameter %s\n", param);
    else if ((wrong = dtoverlay_apply_override(in, param, data, length, value)))
        fw_log("tree: can't do %s=%s (%d)\n", param, value, wrong);
}

/* Several, separated by commas. */
static void apply_params(DTBLOB_T *overlay, const char *text)
{
    char param[MOST_NAME];
    while (*text) {
        uint32_t length = strcspn(text, ",");
        if (length && length < sizeof param) {
            memcpy(param, text, length);
            param[length] = 0;
            while (length && (param[length - 1] == ' ' || param[length - 1] == '\t'))
                param[--length] = 0;
            apply_param(overlay, param);
        }
        text += length;
        if (*text)
            text++;
    }
}

/* "name", or "name,param=value,...". */
static DTBLOB_T *open_overlay(const char *prefix, const char *text)
{
    char name[MOST_NAME], path[256];
    uint32_t length = strcspn(text, ",: \t"), size, room;
    if (!length)
        return 0;
    if (length >= sizeof name)
        length = sizeof name - 1;
    memcpy(name, text, length);
    name[length] = 0;
    const char *also = text + length;

    /* Some have other names on different boards, which can have parameters of their own. */
    const char *mapped = dtoverlay_remap_overlay(name);
    if (!mapped)
        return 0;
    uint32_t mapped_length = strcspn(mapped, ",");
    if (snprintf(path, sizeof path, "%s%.*s.dtbo", prefix, (int)mapped_length, mapped) >= (int)sizeof path)
        return 0;
    void *data = load(path, MOST_GROWTH, &size, &room);
    DTBLOB_T *overlay = data ? import(data, size, room) : 0;
    if (!overlay || dtoverlay_fixup_overlay(tree, overlay)) {
        fw_log("tree: can't use %s\n", path);
        return 0;
    }
    fw_log("tree: %s\n", path);
    apply_params(overlay, mapped + mapped_length);
    if (*also == ',' || *also == ':')
        apply_params(overlay, also + 1);
    return overlay;
}

/* An overlay is only merged once its parameters are known: when there's another, or no more. */
static void merge(DTBLOB_T *overlay)
{
    if (!overlay)
        return;
    memcpy(spare, tree->fdt, MOST_TREE);
    const DTBLOB_T before = *tree;
    int wrong = dtoverlay_merge_overlay(tree, overlay);
    if (wrong) {
        fw_log("tree: that overlay failed (%d), so it's left out\n", wrong);
        *tree = before;
        memcpy(tree->fdt, spare, MOST_TREE);
    }
}

/* The next of these options, in the order they're in the file. */
static const char *next_option(uint32_t *at, bool *is_overlay)
{
    static const char *const names[] = {
        "dtoverlay", "device_tree_overlay", "dtparam", "device_tree_param",
    };
    const char *found = 0;
    uint32_t first = ~0u;
    for (uint32_t i = 0; i < 4; i++) {
        uint32_t after = *at;
        const char *value = config_each(names[i], &after);
        if (value && after < first) {
            first = after;
            found = value;
            *is_overlay = i < 2;
        }
    }
    if (found)
        *at = first;
    return found;
}

static void apply_options(const char *prefix)
{
    const uint32_t mark = heap_mark();
    DTBLOB_T *overlay = 0;
    const char *text;
    bool is_overlay;
    for (uint32_t at = 0; (text = next_option(&at, &is_overlay)); ) {
        if (is_overlay) {
            merge(overlay);
            heap_release(mark);
            overlay = open_overlay(prefix, text);
        } else {
            apply_params(overlay, text);
        }
    }
    merge(overlay);
    heap_release(mark);
}

/* --- what the firmware adds --- */

static bool failed;

static int node(const char *path)
{
    int n = dtoverlay_create_node(tree, path, 0);
    if (n < 0)
        failed = true;
    return n;
}

static void set(const char *path, const char *name, const void *data, uint32_t size)
{
    int n = node(path);
    if (n >= 0 && fdt_setprop(tree->fdt, n, name, data, (int)size))
        failed = true;
}
static void set_text(const char *path, const char *name, const char *text)
{
    set(path, name, text, strlen(text) + 1);
}
static void set_numbers(const char *path, const char *name, uint32_t count, const uint32_t *v)
{
    fdt32_t cells[4];
    for (uint32_t i = 0; i < count && i < 4; i++)
        cells[i] = cpu_to_fdt32(v[i]);
    set(path, name, cells, count * 4);
}
#define SET(path, name, ...) do { const uint32_t v[] = { __VA_ARGS__ }; \
                                  set_numbers(path, name, sizeof v / 4, v); } while (0)

/* The kernel's name for the serial port that "serial0" is. */
static const char *serial_name(void)
{
    const char *path = dtoverlay_get_alias(tree, "serial0");
    return path && strstr(path, "serial@7e215040") ? "ttyS0" : "ttyAMA0";
}

/* Is the older framebuffer driver on, which asks us for its framebuffer? Linux's bcm2708_fb, or NetBSD's genfb. */
static bool older_driver(const void *fdt)
{
    int n = fdt_path_offset(fdt, "/soc/fb");
    const char *status = n >= 0 ? fdt_getprop(fdt, n, "status", 0) : 0;
    return n >= 0 && (!status || strcmp(status, "disabled"));
}

/* That driver can't ask which way round red and blue are, and guesses wrong unless it's told. */
static const char *colour_order(const char *old)
{
    static const char option[] = "bcm2708_fb.fbswap=";
    return !older_driver(tree->fdt) || (old && strstr(old, option)) || strstr(boot.command_line, option) ?
           "" : "bcm2708_fb.fbswap=1 ";
}

/* What the tree has, then ours, then cmdline.txt. */
static void add_command_line(uint32_t serial)
{
    const uint32_t most = 4096;
    char *line = malloc(most);
    int n = fdt_path_offset(tree->fdt, "/chosen");
    const char *old = n >= 0 ? fdt_getprop(tree->fdt, n, "bootargs", 0) : 0;
    if (!line) {
        failed = true;
        return;
    }
    uint32_t length = (uint32_t)snprintf(line, most / 2, "%s%s", old ? old : "", old && *old ? " " : "");
    if (length >= most / 2) {
        fw_log("tree: the command line is too long\n");
        length = 0;
    }
    /* A USB network adapter with no address of its own gets this one. */
    length += (uint32_t)snprintf(line + length, most - length,
                                 "smsc95xx.macaddr=B8:27:EB:%02X:%02X:%02X vc_mem.mem_base=0x%x "
                                 "vc_mem.mem_size=0x%x %s%s", (unsigned)(serial >> 16 & 0xFF),
                                 (unsigned)(serial >> 8 & 0xFF), (unsigned)(serial & 0xFF),
                                 (unsigned)boot.gpu_start, (unsigned)RAM_SIZE, display_for_linux(),
                                 colour_order(old));
    static const char from[] = "console=serial0";
    for (const char *s = boot.command_line; *s && length < most - 32; ) {
        bool word = s == boot.command_line || s[-1] == ' ';
        char after = word && !strncmp(s, from, sizeof from - 1) ? s[sizeof from - 1] : 'x';
        if (after == ',' || after == ' ' || !after) {
            length += (uint32_t)snprintf(line + length, most - length, "console=%s", serial_name());
            s += sizeof from - 1;
        } else {
            line[length++] = *s++;
        }
    }
    line[length] = 0;
    if (length >= COMMAND_LINE)
        fw_log("tree: Linux will only use %u of the command line's %u characters\n", COMMAND_LINE - 1,
               (unsigned)length);
    set_text("/chosen", "bootargs", line);
}

static void describe_board(void)
{
    char text[64];
    const uint32_t serial = chip_serial(), revision = chip_revision();
    const uint32_t gpu_size = RAM_SIZE - boot.gpu_start;

    int length;
    const char *model = fdt_getprop(tree->fdt, 0, "model", &length);
    if (snprintf(text, sizeof text, "%s Rev 1.%u", model ? model : "Raspberry Pi Zero",
                 (unsigned)(revision & 15)) < (int)sizeof text)
        set_text("/", "model", text);
    snprintf(text, sizeof text, "%016x", (unsigned)serial);
    set_text("/", "serial-number", text);
    SET("/", "memreserve", boot.gpu_start, gpu_size);
    const char *memory = fdt_path_offset(tree->fdt, "/memory@0") >= 0 ? "/memory@0" : "/memory";
    set_text(memory, "device_type", "memory");
    SET(memory, "reg", 0, boot.arm_size);
    SET("/axi/vc_mem", "reg", boot.gpu_start, RAM_SIZE, 0x40000000);
    SET("/system", "linux,revision", revision);
    SET("/system", "linux,serial", 0, serial);
    /* To see from Linux: xxd /proc/device-tree/chosen/serial-fault */
    uint32_t why[CHIP_FAULT];
    if (chip_fault(why))
        SET("/chosen", "serial-fault", why[0], why[1], why[2], why[3]);

    const char *os_prefix = config_text("os_prefix"), *prefix = config_text("overlay_prefix");
    set_text("/chosen", "os_prefix", os_prefix ? os_prefix : "");
    set_text("/chosen", "overlay_prefix", prefix ? prefix : "overlays/");
    SET("/chosen", "rpi-boardrev-ext", chip_revision_more());
    SET("/chosen", "rpi-sdram-size-gbit", RAM_SIZE >> 27);
    const char bootloader[] = "/chosen/bootloader";
    SET(bootloader, "boot-mode", 1);        /* an SD card */
    SET(bootloader, "partition", fat_partition());
    SET(bootloader, "rsts", reg_read(PM_RSTS));
    SET(bootloader, "tryboot", 0);
    add_command_line(serial);
}

/* VCHIQ is how Linux talks to programs in Broadcom's firmware, for its sound, camera and codecs. We have
 * none, so its driver would only fail. */
static void turn_off_vchiq(void)
{
    int n = fdt_node_offset_by_compatible(tree->fdt, -1, "brcm,bcm2835-vchiq");
    if (n >= 0 && fdt_setprop_string(tree->fdt, n, "status", "disabled"))
        failed = true;
}

/* --- */

uint32_t tree_build(const char *file, const char *overlays)
{
    const uint32_t start = now_us();
    char path[256];
    uint32_t size, room;
    failed = false;
    heap_init(boot_work_memory(TREE_WORK), TREE_WORK_SIZE);
    dtoverlay_set_logging_func(log_line);
    dtoverlay_enable_debug(config_number("dtdebug", 0));

    void *data = load(file, MOST_TREE, &size, &room);
    tree = data ? import(data, size, MOST_TREE) : 0;
    spare = malloc(MOST_TREE);
    if (!tree || !spare) {
        fw_log("tree: can't use %s\n", file);
        return 0;
    }
    int length;
    const char *compatible = fdt_getprop(tree->fdt, 0, "compatible", &length);
    uint32_t map_size;
    FILE *map = 0;
    if (snprintf(path, sizeof path, "%soverlay_map.dtb", overlays) < (int)sizeof path) {
        void *map_data = load(path, 0, &map_size, &room);
        if (map_data && map_size >= sizeof(struct fdt_header) && !fdt_check_header(map_data) &&
            fdt_totalsize(map_data) <= map_size)
            map = fmemopen(map_data, map_size, "r");
    }
    dtoverlay_init_map_from_fp(map, compatible, compatible ? length : 0);

    /* Raspberry Pi's trees have these already, and others may not: which I2C bus is on the pins. */
    if (!dtoverlay_find_override(tree, "i2c_arm", &length)) {
        static const char *const same[][2] = {
            { "i2c_arm", "i2c1" }, { "i2c", "i2c1" }, { "i2c_vc", "i2c0" },
            { "i2c_arm_baudrate", "i2c1_baudrate" }, { "i2c_baudrate", "i2c1_baudrate" },
            { "i2c_vc_baudrate", "i2c0_baudrate" },
        };
        for (uint32_t i = 0; i < sizeof same / sizeof same[0]; i++)
            dtoverlay_set_synonym(tree, same[i][0], same[i][1]);
    }

    apply_options(overlays);
    describe_board();
    turn_off_vchiq();
    if (failed) {
        fw_log("tree: there's no room for everything\n");
        return 0;
    }
    dtoverlay_pack_dtb(tree);
    size = fdt_totalsize(tree->fdt);
    fw_log("tree: %s, %u bytes, in %u ms\n", file, (unsigned)size, (unsigned)((now_us() - start) / 1000));
    return size + LATER;
}

void tree_put(uint32_t address, uint32_t room)
{
    void *to = arm_memory(address);
    memcpy(to, tree->fdt, room - LATER);
    fdt_set_totalsize(to, room);
}

bool tree_initrd(uint32_t address, uint32_t start, uint32_t end)
{
    void *to = arm_memory(address);
    int n = fdt_path_offset(to, "/chosen");
    return n >= 0 && !fdt_setprop_u32(to, n, "linux,initrd-start", start) &&
           !fdt_setprop_u32(to, n, "linux,initrd-end", end);
}

bool tree_screen(uint32_t address, uint32_t pixels, uint32_t width, uint32_t height, uint32_t pitch,
                 uint32_t depth)
{
    void *to = arm_memory(address);
    if (older_driver(to))
        return false;

    char path[48];
    const char *name = path + snprintf(path, sizeof path, "/chosen/");
    snprintf(path, sizeof path, "/chosen/framebuffer@%x", (unsigned)pixels);
    int n = fdt_path_offset(to, "/aliases");
    if (n >= 0)
        fdt_setprop_string(to, n, "display0", path);
    n = fdt_path_offset(to, "/chosen");
    if (n < 0 || fdt_setprop_u32(to, n, "#address-cells", 1) || fdt_setprop_u32(to, n, "#size-cells", 1) ||
        fdt_setprop_string(to, n, "compatible", "simple_bus") || fdt_setprop_empty(to, n, "ranges"))
        return false;
    n = fdt_add_subnode(to, n, name);
    const fdt32_t where[2] = { cpu_to_fdt32(pixels), cpu_to_fdt32(pitch * height) };
    return n >= 0 && !fdt_setprop_string(to, n, "status", "okay") &&
           !fdt_setprop_u32(to, n, "stride", pitch) && !fdt_setprop_u32(to, n, "height", height) &&
           !fdt_setprop_u32(to, n, "width", width) && !fdt_setprop(to, n, "reg", where, sizeof where) &&
           !fdt_setprop_string(to, n, "format", depth == 32 ? "a8r8g8b8" : "r5g6b5") &&
           /* Last: without it, Linux ignores the rest. */
           !fdt_setprop_string(to, n, "compatible", "simple-framebuffer");
}
