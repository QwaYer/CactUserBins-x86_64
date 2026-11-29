/*
 * i915probe — exercise the CactOS i915 driver's private ioctl range.
 *
 * Runs the bufmgr-initialisation path a Mesa/libdrm client walks: VERSION,
 * I915 GETPARAM, QUERY(ENGINE_INFO), GEM_CREATE and GEM_MMAP_OFFSET + mmap.
 * /dev/dri/card0 exists only after `modload i915.cctk`, so load the module
 * first.  Every step prints what it got, so a failure is localised.
 *
 * The i915 structs are defined here because the kernel's DRM uapi directory
 * (-Ddrmuapi) ships drm.h/drm_mode.h but not i915_drm.h.
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include <drm.h>

/* ── i915 uapi (include/uapi/drm/i915_drm.h), the subset used here ───────── */

struct drm_i915_getparam {
    int32_t  param;
    uint32_t pad;
    int32_t *value;
};

struct drm_i915_gem_create {
    uint64_t size;
    uint32_t handle;
    uint32_t pad;
};

struct drm_i915_gem_mmap_offset {
    uint32_t handle;
    uint32_t pad;
    uint64_t offset;
    uint64_t flags;
};

struct drm_i915_query {
    uint32_t num_items;
    uint32_t flags;
    uint64_t items_ptr;
};

struct drm_i915_query_item {
    uint64_t query_id;
    int32_t  length;
    uint32_t flags;
    uint64_t data_ptr;
};

struct i915_engine_class_instance { uint16_t engine_class, engine_instance; };

struct drm_i915_engine_info {
    struct i915_engine_class_instance engine;
    uint32_t rsvd0;
    uint64_t flags;
    uint64_t capabilities;
    uint16_t logical_instance;
    uint16_t rsvd1[3];
    uint64_t rsvd2[3];
};

struct drm_i915_query_engine_info {
    uint32_t num_engines;
    uint32_t rsvd[3];
    struct drm_i915_engine_info engines[16];
};

#define DRM_IOCTL_I915_GETPARAM        DRM_IOWR(DRM_COMMAND_BASE + 0x06, struct drm_i915_getparam)
#define DRM_IOCTL_I915_GEM_CREATE      DRM_IOWR(DRM_COMMAND_BASE + 0x1b, struct drm_i915_gem_create)
#define DRM_IOCTL_I915_GEM_MMAP_OFFSET DRM_IOWR(DRM_COMMAND_BASE + 0x24, struct drm_i915_gem_mmap_offset)
#define DRM_IOCTL_I915_QUERY           DRM_IOWR(DRM_COMMAND_BASE + 0x39, struct drm_i915_query)

#define I915_PARAM_CHIPSET_ID      4
#define I915_PARAM_REVISION        32
#define DRM_I915_QUERY_ENGINE_INFO 2

static int fail(const char *what) {
    printf("i915probe: %s failed: errno=%d\n", what, errno);
    return 1;
}

int main(void) {
    int fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0) {
        printf("i915probe: open /dev/dri/card0: errno=%d (modload i915.cctk first?)\n",
               errno);
        return 1;
    }
    printf("i915probe: opened /dev/dri/card0\n");

    /* VERSION — proves the private range is reached and the device is ours. */
    {
        struct drm_version v;
        char name[64];
        memset(&v, 0, sizeof(v));
        memset(name, 0, sizeof(name));
        v.name = name;
        v.name_len = sizeof(name) - 1;
        if (ioctl(fd, DRM_IOCTL_VERSION, &v) != 0)
            return fail("VERSION");
        printf("i915probe: driver '%s' %d.%d.%d\n", name, v.version_major,
               v.version_minor, v.version_patchlevel);
    }

    /* GETPARAM — chip identification. */
    {
        int32_t val = 0;
        struct drm_i915_getparam gp;
        gp.param = I915_PARAM_CHIPSET_ID;
        gp.pad = 0;
        gp.value = &val;
        if (ioctl(fd, DRM_IOCTL_I915_GETPARAM, &gp) != 0)
            return fail("GETPARAM(CHIPSET_ID)");
        printf("i915probe: CHIPSET_ID = 0x%04x\n", (unsigned)val);

        val = 0;
        gp.param = I915_PARAM_REVISION;
        if (ioctl(fd, DRM_IOCTL_I915_GETPARAM, &gp) != 0)
            return fail("GETPARAM(REVISION)");
        printf("i915probe: REVISION   = %d\n", val);
    }

    /* QUERY(ENGINE_INFO) — length probe, then fetch. */
    {
        static struct drm_i915_query_engine_info ei;
        struct drm_i915_query_item item;
        struct drm_i915_query q;
        memset(&ei, 0, sizeof(ei));
        memset(&item, 0, sizeof(item));
        item.query_id = DRM_I915_QUERY_ENGINE_INFO;
        item.length = 0;                 /* probe for the required size */
        item.data_ptr = 0;
        memset(&q, 0, sizeof(q));
        q.num_items = 1;
        q.items_ptr = (uint64_t)(uintptr_t)&item;
        if (ioctl(fd, DRM_IOCTL_I915_QUERY, &q) != 0)
            return fail("QUERY(engine_info probe)");
        printf("i915probe: QUERY engine_info needs %d bytes\n", item.length);

        item.length = (int32_t)sizeof(ei);
        item.data_ptr = (uint64_t)(uintptr_t)&ei;
        if (ioctl(fd, DRM_IOCTL_I915_QUERY, &q) != 0)
            return fail("QUERY(ENGINE_INFO)");
        unsigned n = ei.num_engines;
        if (n > 16) n = 16;
        printf("i915probe: %u engine(s):", ei.num_engines);
        for (unsigned i = 0; i < n; i++)
            printf(" class%u/%u", ei.engines[i].engine.engine_class,
                   ei.engines[i].engine.engine_instance);
        printf("\n");
    }

    /* GEM_CREATE + GEM_MMAP_OFFSET + mmap — a buffer a bufmgr would allocate. */
    {
        struct drm_i915_gem_create c;
        struct drm_i915_gem_mmap_offset mo;
        memset(&c, 0, sizeof(c));
        c.size = 4096;
        if (ioctl(fd, DRM_IOCTL_I915_GEM_CREATE, &c) != 0)
            return fail("GEM_CREATE");
        printf("i915probe: GEM_CREATE -> handle %u, size %lu\n", c.handle,
               (unsigned long)c.size);

        memset(&mo, 0, sizeof(mo));
        mo.handle = c.handle;
        mo.flags = 1;                    /* I915_MMAP_OFFSET_WC */
        if (ioctl(fd, DRM_IOCTL_I915_GEM_MMAP_OFFSET, &mo) != 0)
            return fail("GEM_MMAP_OFFSET");
        printf("i915probe: GEM_MMAP_OFFSET -> offset 0x%lx\n",
               (unsigned long)mo.offset);

        void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                       (off_t)mo.offset);
        if (p == MAP_FAILED)
            return fail("mmap(GEM)");
        ((volatile uint32_t *)p)[0] = 0xdeadbeefu;
        uint32_t got = ((volatile uint32_t *)p)[0];
        printf("i915probe: mmap ok, wrote 0xdeadbeef, read 0x%08x\n", (unsigned)got);
        munmap(p, 4096);
    }

    close(fd);
    printf("i915probe: all steps passed\n");
    return 0;
}
