// SPDX-License-Identifier: GPL-2.0-only
#include "fat.h"
#include "hw.h"
#include "sd.h"

#define WORDS   (SD_BLOCK / 4)

static uint32_t buffer[WORDS];
static uint32_t buffered;                       /* which block; 0 for none (never needed twice) */

static bool fat32;
static uint32_t fat_start, data_start, cluster_blocks, cluster_count;
static uint32_t root_start, root_blocks;        /* FAT16: not in clusters */
static uint32_t root_cluster;                   /* FAT32 */

static bool load_buffer(uint32_t block)
{
    if (block && block == buffered)
        return true;
    buffered = 0;
    if (!sd_read(block, 1, buffer))
        return false;
    buffered = block;
    return true;
}

/* Little-endian values from the buffer, at any alignment. */
static uint32_t get8(uint32_t at) { return buffer[at / 4] >> at % 4 * 8 & 0xFF; }
static uint32_t get16(uint32_t at) { return get8(at) | get8(at + 1) << 8; }
static uint32_t get32(uint32_t at) { return get16(at) | get16(at + 2) << 16; }

static bool try_volume(uint32_t start)
{
    if (!load_buffer(start) || get16(510) != 0xAA55 || get16(11) != SD_BLOCK)
        return false;
    cluster_blocks = get8(13);
    uint32_t reserved = get16(14), fats = get8(16);
    if (!cluster_blocks || cluster_blocks & (cluster_blocks - 1) || !reserved || !fats)
        return false;
    uint32_t root_entries = get16(17);
    uint32_t total = get16(19) ? get16(19) : get32(32);
    /* As Linux does, not by the number of clusters: mkfs.vfat -F 32 makes FAT32 of any size. */
    fat32 = !get16(22);
    uint32_t fat_blocks = fat32 ? get32(36) : get16(22);
    if (!fat_blocks)
        return false;
    root_blocks = (root_entries * 32 + SD_BLOCK - 1) / SD_BLOCK;
    fat_start = start + reserved;
    root_start = fat_start + fats * fat_blocks;
    data_start = root_start + root_blocks;
    if (total <= data_start - start)
        return false;
    cluster_count = (total - (data_start - start)) / cluster_blocks;
    if (!fat32 && cluster_count < 4085)
        return false;                           /* FAT12: too small for any SD card */
    root_cluster = fat32 ? get32(44) : 0;
    fw_log("fat: FAT%u at block %u\n", fat32 ? 32 : 16, (unsigned)start);
    return true;
}

static uint32_t partition;
uint32_t fat_partition(void) { return partition; }

bool fat_init(void)
{
    if (!load_buffer(0))
        return false;
    uint32_t starts[4];
    bool table = get16(510) == 0xAA55;
    for (uint32_t i = 0; i < 4; i++)
        starts[i] = table && get8(446 + i * 16 + 4) ? get32(446 + i * 16 + 8) : 0;
    for (uint32_t i = 0; i < 4; i++)
        if (starts[i] && try_volume(starts[i])) {
            partition = i + 1;
            return true;
        }
    if (try_volume(0))                          /* a card without a partition table */
        return true;
    fw_log("fat: no FAT16 or FAT32 partition\n");
    return false;
}

/* The one after it; 0 at the end, or if it can't be read. */
static uint32_t next_cluster(uint32_t cluster)
{
    uint32_t at = cluster * (fat32 ? 4 : 2);
    if (!load_buffer(fat_start + at / SD_BLOCK))
        return 0;
    uint32_t next = fat32 ? get32(at % SD_BLOCK) & 0x0FFFFFFF : get16(at % SD_BLOCK);
    return next >= 2 && next < cluster_count + 2 ? next : 0;
}

static uint32_t cluster_block(uint32_t cluster)
{
    return data_start + (cluster - 2) * cluster_blocks;
}

/* A folder's entries, one after another. */
struct folder {
    uint32_t cluster;                       /* 0 for FAT16's top folder */
    uint32_t block, blocks_left, at;
    uint32_t clusters_seen;                 /* a damaged card could go round for ever */
};

static struct folder open_folder(uint32_t cluster)
{
    if (!cluster)                           /* the top one: what ".." has there, too */
        cluster = root_cluster;
    if (!cluster)
        return (struct folder){ 0, root_start, root_blocks, 0, 0 };
    return (struct folder){ cluster, cluster_block(cluster), cluster_blocks, 0, 0 };
}

/* Get the next entry into the buffer. False at the end. */
static bool next_entry(struct folder *f, uint32_t *entry)
{
    if (f->at == SD_BLOCK) {
        f->at = 0;
        f->block++;
        f->blocks_left--;
    }
    if (!f->blocks_left) {
        if (!f->cluster || ++f->clusters_seen > cluster_count)
            return false;
        f->cluster = next_cluster(f->cluster);
        if (!f->cluster)
            return false;
        f->block = cluster_block(f->cluster);
        f->blocks_left = cluster_blocks;
    }
    if (!load_buffer(f->block) || !get8(f->at))
        return false;
    *entry = f->at;
    f->at += 32;
    return true;
}

static char capital(char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c; }

/* Is `name` the same as this much of a path? */
static bool same_name(const char *name, const char *part, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++)
        if (!name[i] || capital(name[i]) != capital(part[i]))
            return false;
    return !name[length];
}

/* "KERNEL  IMG" to "KERNEL.IMG". */
static void short_name(uint32_t entry, char name[13])
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < 11; i++) {
        char c = (char)get8(entry + i);
        if (c == ' ')
            continue;
        if (i == 8)
            name[n++] = '.';
        name[n++] = c;
    }
    name[n] = 0;
}

/* A long name is in the entries before the file's own, last part first, 13 characters in each. */
#define LONG_PARTS      20u
#define PART_LENGTH     13u
static char long_name[LONG_PARTS * PART_LENGTH + 1];
static uint32_t parts_left;                 /* before it's complete */
static uint32_t long_checksum;              /* of the short name that it belongs to */
static bool have_long;

static void add_long_part(uint32_t entry)
{
    static const uint8_t places[PART_LENGTH] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint32_t order = get8(entry), number = order & 0x3F;
    if (order & 0x40) {
        have_long = number && number <= LONG_PARTS;
        long_checksum = get8(entry + 13);
        parts_left = number;
        if (have_long)
            long_name[number * PART_LENGTH] = 0;
    }
    if (!have_long || number != parts_left || get8(entry + 13) != long_checksum) {
        have_long = false;
        return;
    }
    parts_left--;
    for (uint32_t i = 0; i < PART_LENGTH; i++) {
        uint32_t c = get16(entry + places[i]);
        long_name[parts_left * PART_LENGTH + i] = c < 0x80 ? (char)c : '\x7F';
    }
}

static bool long_name_is_for(uint32_t entry)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 11; i++)
        sum = ((sum >> 1 | sum << 7) + get8(entry + i)) & 0xFF;
    return have_long && !parts_left && sum == long_checksum;
}

static bool find_in(uint32_t folder, const char *part, uint32_t length, bool want_folder,
                    struct fat_file *found)
{
    struct folder f = open_folder(folder);
    uint32_t entry;
    have_long = false;
    while (next_entry(&f, &entry)) {
        uint32_t kind = get8(entry + 11) & 0x3F;
        if (get8(entry) == 0xE5) {              /* deleted */
            have_long = false;
            continue;
        }
        if (kind == 0x0F) {
            add_long_part(entry);
            continue;
        }
        char name[13];
        short_name(entry, name);
        bool same = !(kind & 0x08) && !(kind & 0x10) == !want_folder &&
                    (same_name(name, part, length) ||
                     (long_name_is_for(entry) && same_name(long_name, part, length)));
        have_long = false;
        if (same) {
            found->cluster = get16(entry + 26) | (fat32 ? get16(entry + 20) << 16 : 0);
            found->size = get32(entry + 28);
            return true;
        }
    }
    return false;
}

static bool in_range(uint32_t cluster) { return cluster >= 2 && cluster < cluster_count + 2; }

bool fat_open(const char *path, struct fat_file *file)
{
    uint32_t folder = 0;
    for (;;) {
        while (*path == '/')
            path++;
        uint32_t length = 0;
        while (path[length] && path[length] != '/')
            length++;
        bool last = !path[length];
        if (!length || !find_in(folder, path, length, !last, file))
            return false;
        if (last)
            return true;
        folder = file->cluster;
        if (folder && !in_range(folder))
            return false;
        path += length;
    }
}

uint32_t fat_read(const struct fat_file *file, uint32_t *to, uint32_t max)
{
    if (!file->size || file->size > max) {
        fw_log("fat: %u bytes is empty or too big\n", (unsigned)file->size);
        return 0;
    }
    uint32_t left = (file->size - 1) / SD_BLOCK + 1, cluster = file->cluster;
    while (left) {
        if (!in_range(cluster)) {
            fw_log("fat: a file is cut short\n");
            return 0;
        }
        /* As much as is in one piece. */
        uint32_t first = cluster, blocks = 0;
        do {
            blocks += cluster_blocks;
            cluster = blocks < left ? next_cluster(cluster) : 0;
        } while (cluster && cluster == first + blocks / cluster_blocks);
        if (blocks > left)
            blocks = left;
        if (!sd_read(cluster_block(first), blocks, to))
            return 0;
        left -= blocks;
        to += blocks * WORDS;
    }
    return file->size;
}

uint32_t fat_load(const char *path, uint32_t *to, uint32_t max)
{
    struct fat_file file;
    if (!fat_open(path, &file)) {
        fw_log("fat: no %s\n", path);
        return 0;
    }
    return fat_read(&file, to, max);
}
