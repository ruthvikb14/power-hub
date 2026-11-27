/*
 * SPDX-License-Identifier: MIT
 *
 * kv_backend_t on top of Zephyr NVS.
 *
 * NVS is log-structured: nvs_read_hist() exposes older versions of an id,
 * which is exactly what settings_store needs for its two-copy fallback.
 * NVS skips writes identical to the latest version; the sequence number in
 * the settings frame guarantees consecutive copies differ.
 */
#include <zephyr/drivers/flash.h>
#include <zephyr/fs/nvs.h>
#include <zephyr/storage/flash_map.h>

#include "kv_backend.h"

#define KV_PARTITION        storage_partition
#define KV_PARTITION_DEVICE FIXED_PARTITION_DEVICE(KV_PARTITION)
#define KV_PARTITION_OFFSET FIXED_PARTITION_OFFSET(KV_PARTITION)
#define KV_SECTOR_COUNT     4

static struct nvs_fs g_fs;

static int nvs_kv_write(void *ctx, uint16_t id, const void *data, size_t len)
{
    ssize_t rc = nvs_write(ctx, id, data, len);
    return rc < 0 ? (int)rc : (int)len;
}

static int nvs_kv_read_hist(void *ctx, uint16_t id, void *buf, size_t len, unsigned age)
{
    ssize_t rc = nvs_read_hist(ctx, id, buf, len, (uint16_t)age);
    return (int)rc; /* stored length, or -ENOENT */
}

int kv_nvs_init(kv_backend_t *out)
{
    struct flash_pages_info info;
    int rc;

    g_fs.flash_device = KV_PARTITION_DEVICE;
    if (!device_is_ready(g_fs.flash_device)) {
        return -ENODEV;
    }
    g_fs.offset = KV_PARTITION_OFFSET;
    rc = flash_get_page_info_by_offs(g_fs.flash_device, g_fs.offset, &info);
    if (rc) {
        return rc;
    }
    g_fs.sector_size = (uint16_t)info.size;
    g_fs.sector_count = KV_SECTOR_COUNT;

    rc = nvs_mount(&g_fs);
    if (rc) {
        return rc;
    }
    out->write = nvs_kv_write;
    out->read_hist = nvs_kv_read_hist;
    out->ctx = &g_fs;
    return 0;
}
