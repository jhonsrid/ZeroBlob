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
    if (!sd_read(block, buffer))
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
    uint32_t fat_blocks = get16(22) ? get16(22) : get32(36);
    root_blocks = (root_entries * 32 + SD_BLOCK - 1) / SD_BLOCK;
    fat_start = start + reserved;
    root_start = fat_start + fats * fat_blocks;
    data_start = root_start + root_blocks;
    if (total <= data_start - start)
        return false;
    cluster_count = (total - (data_start - start)) / cluster_blocks;
    if (cluster_count < 4085)
        return false;                           /* FAT12: too small for any SD card */
    fat32 = cluster_count >= 65525;
    root_cluster = fat32 ? get32(44) : 0;
    fw_log("fat: FAT%u at block %u\n", fat32 ? 32 : 16, (unsigned)start);
    return true;
}

bool fat_init(void)
{
    if (!load_buffer(0))
        return false;
    uint32_t starts[4];
    bool table = get16(510) == 0xAA55;
    for (uint32_t i = 0; i < 4; i++)
        starts[i] = table && get8(446 + i * 16 + 4) ? get32(446 + i * 16 + 8) : 0;
    for (uint32_t i = 0; i < 4; i++)
        if (starts[i] && try_volume(starts[i]))
            return true;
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

/* Look through a run of the folder's blocks: 1 found, 0 not here, -1 the end of the folder. */
static int find_in(uint32_t block, uint32_t count, const char name[11], uint32_t *cluster,
                   uint32_t *size)
{
    for (; count--; block++) {
        if (!load_buffer(block))
            return -1;
        for (uint32_t entry = 0; entry < SD_BLOCK; entry += 32) {
            if (!get8(entry))
                return -1;
            if (get8(entry + 11) & 0x18)        /* a folder, a label, or part of a long name */
                continue;
            uint32_t i = 0;
            while (i < 11 && get8(entry + i) == (uint8_t)name[i])
                i++;
            if (i == 11) {
                *cluster = get16(entry + 26) | (fat32 ? get16(entry + 20) << 16 : 0);
                *size = get32(entry + 28);
                return 1;
            }
        }
    }
    return 0;
}

uint32_t fat_load(const char name[11], uint32_t *to, uint32_t max)
{
    uint32_t cluster = 0, size = 0;
    int found = 0;
    if (!fat32)
        found = find_in(root_start, root_blocks, name, &cluster, &size);
    else
        for (uint32_t c = root_cluster, n = 0; c >= 2 && !found && n < cluster_count; n++) {
            found = find_in(cluster_block(c), cluster_blocks, name, &cluster, &size);
            c = found ? 0 : next_cluster(c);
        }
    if (found != 1 || !size || size > max) {
        fw_log(found == 1 ? "fat: %s is empty or too big\n" : "fat: no %s\n", name);
        return 0;
    }
    uint32_t left = (size + SD_BLOCK - 1) / SD_BLOCK;
    while (left) {
        if (cluster < 2 || cluster >= cluster_count + 2) {
            fw_log("fat: %s is cut short\n", name);
            return 0;
        }
        for (uint32_t i = 0; i < cluster_blocks && left; i++, left--, to += WORDS)
            if (!sd_read(cluster_block(cluster) + i, to))
                return 0;
        if (left)
            cluster = next_cluster(cluster);
    }
    return size;
}
