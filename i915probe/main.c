/*
 * i915probe — exercise the CactOS i915 driver's private ioctl range.
 *
 * Runs the bufmgr-initialisation path a Mesa/libdrm client walks: VERSION,
 * I915 GETPARAM, QUERY(ENGINE_INFO), GEM_CREATE(+EXT) and GEM_MMAP_OFFSET +
 * mmap, then the command-submission *setup* the render path builds next:
 * GEM_VM_CREATE (per-process page tables), GEM_CONTEXT_CREATE_EXT bound to
 * that VM, GEM_WAIT, and the matching destroys.  /dev/dri/card0 exists only
 * after `modload i915.cctk`, so load the module first — and read dmesg for the
 * GT bring-up line (`i915: GT up ...`).  Every step prints what it got, so a
 * failure is localised.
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

struct drm_i915_gem_create_ext {
    uint64_t size;
    uint32_t handle;
    uint32_t flags;        /* I915_GEM_CREATE_EXT_FLAG_* (none supported) */
    uint64_t extensions;   /* user pointer to an extension chain; 0 = plain */
};

struct drm_i915_gem_mmap_offset {
    uint32_t handle;
    uint32_t pad;
    uint64_t offset;
    uint64_t flags;
};

struct drm_i915_gem_wait {
    uint32_t bo_handle;
    uint32_t flags;
    int64_t  timeout_ns;
};

struct drm_i915_gem_exec_object2 {
    uint32_t handle;
    uint32_t relocation_count;
    uint64_t relocs_ptr;
    uint64_t alignment;
    uint64_t offset;        /* in/out: softpin / bound graphics address */
    uint64_t flags;         /* EXEC_OBJECT_* */
    uint64_t rsvd1;
    uint64_t rsvd2;
};

struct drm_i915_gem_execbuffer2 {
    uint64_t buffers_ptr;
    uint32_t buffer_count;
    uint32_t batch_start_offset;
    uint32_t batch_len;
    uint32_t DR1;
    uint32_t DR4;
    uint32_t num_cliprects;
    uint64_t cliprects_ptr;
    uint64_t flags;
    uint64_t rsvd1;         /* context id */
    uint64_t rsvd2;
};

struct drm_i915_gem_vm_control {
    uint64_t extensions;   /* user pointer; must be 0 */
    uint32_t flags;
    uint32_t vm_id;        /* in for destroy, out for create */
};

struct drm_i915_gem_context_create_ext {
    uint32_t ctx_id;       /* out */
    uint32_t flags;        /* I915_CONTEXT_CREATE_FLAGS_* */
    uint64_t extensions;   /* user pointer to i915_user_extension chain */
};

struct drm_i915_gem_context_destroy {
    uint32_t ctx_id;
    uint32_t pad;
};

struct drm_i915_gem_context_param {
    uint32_t ctx_id;
    uint32_t size;
    uint64_t param;
    uint64_t value;
};

struct i915_user_extension {
    uint64_t next_extension;   /* user pointer; 0 = end of chain */
    uint32_t name;
    uint32_t flags;
    uint32_t rsvd[4];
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

/* ── request numbers (low byte; DRM_COMMAND_BASE is added to nr) ─────────── */

#define DRM_IOCTL_I915_GETPARAM          DRM_IOWR(DRM_COMMAND_BASE + 0x06, struct drm_i915_getparam)
#define DRM_IOCTL_I915_GEM_CREATE        DRM_IOWR(DRM_COMMAND_BASE + 0x1b, struct drm_i915_gem_create)
#define DRM_IOCTL_I915_GEM_MMAP_OFFSET   DRM_IOWR(DRM_COMMAND_BASE + 0x24, struct drm_i915_gem_mmap_offset)
#define DRM_IOCTL_I915_GEM_WAIT          DRM_IOWR(DRM_COMMAND_BASE + 0x2c, struct drm_i915_gem_wait)
#define DRM_IOCTL_I915_GEM_CONTEXT_CREATE  DRM_IOWR(DRM_COMMAND_BASE + 0x2d, struct drm_i915_gem_context_create_ext)
#define DRM_IOCTL_I915_GEM_CONTEXT_DESTROY DRM_IOW(DRM_COMMAND_BASE + 0x2e, struct drm_i915_gem_context_destroy)
#define DRM_IOCTL_I915_QUERY             DRM_IOWR(DRM_COMMAND_BASE + 0x39, struct drm_i915_query)
#define DRM_IOCTL_I915_GEM_EXECBUFFER2   DRM_IOWR(DRM_COMMAND_BASE + 0x29, struct drm_i915_gem_execbuffer2)
#define DRM_IOCTL_I915_GEM_VM_CREATE     DRM_IOWR(DRM_COMMAND_BASE + 0x3a, struct drm_i915_gem_vm_control)
#define DRM_IOCTL_I915_GEM_VM_DESTROY    DRM_IOWR(DRM_COMMAND_BASE + 0x3b, struct drm_i915_gem_vm_control)
#define DRM_IOCTL_I915_GEM_CREATE_EXT    DRM_IOWR(DRM_COMMAND_BASE + 0x3c, struct drm_i915_gem_create_ext)

#define I915_PARAM_CHIPSET_ID      4
#define I915_PARAM_REVISION        32
#define I915_PARAM_HAS_EXECBUF2    9
#define I915_PARAM_HAS_EXEC_SOFTPIN 37
#define DRM_I915_QUERY_ENGINE_INFO 2

#define I915_CONTEXT_CREATE_FLAGS_USE_EXTENSIONS (1u << 0)
#define I915_CONTEXT_CREATE_EXT_SETPARAM 0
#define I915_CONTEXT_PARAM_VM            0x9

#define I915_EXEC_RING_MASK   0x3fu
#define I915_EXEC_RENDER      (1u << 0)
#define I915_EXEC_NO_RELOC    (1u << 11)
#define I915_EXEC_BATCH_FIRST (1u << 18)

#define EXEC_OBJECT_WRITE     (1u << 2)
#define EXEC_OBJECT_PINNED    (1u << 4)

#define MI_BATCH_BUFFER_END   0x05000000u   /* MI_INSTR(0x0a, 0) */

static int fail(const char *what) {
    printf("i915probe: %s failed: errno=%d\n", what, errno);
    return 1;
}

/* Submit an empty batch on the render engine through ctx_id: allocate a batch
 * object, write MI_BATCH_BUFFER_END into it, pin it in the VM at a fixed
 * graphics address and issue GEM_EXECBUFFER2.  The driver runs the batch and
 * returns once its seqno lands. */
static int probe_submit(int fd, uint32_t ctx_id) {
    struct drm_i915_gem_create c;
    memset(&c, 0, sizeof(c));
    c.size = 4096;
    if (ioctl(fd, DRM_IOCTL_I915_GEM_CREATE, &c) != 0)
        return fail("GEM_CREATE(batch)");

    struct drm_i915_gem_mmap_offset mo;
    memset(&mo, 0, sizeof(mo));
    mo.handle = c.handle;
    mo.flags = 1;                            /* WC */
    if (ioctl(fd, DRM_IOCTL_I915_GEM_MMAP_OFFSET, &mo) != 0)
        return fail("GEM_MMAP_OFFSET(batch)");

    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                   (off_t)mo.offset);
    if (p == MAP_FAILED)
        return fail("mmap(batch)");
    ((volatile uint32_t *)p)[0] = MI_BATCH_BUFFER_END;
    ((volatile uint32_t *)p)[1] = 0;
    munmap(p, 4096);

    /* The batch object must be *shared*-backed: a second MAP_SHARED mapping of
     * the same object has to see what the first one wrote.  If the kernel
     * silently fell back to an anonymous mapping (backing resolution failed,
     * so no error surfaced), this reads back zero — and the GPU would then
     * fetch a zero page instead of the batch. */
    void *q = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                   (off_t)mo.offset);
    if (q == MAP_FAILED) {
        printf("i915probe: second mmap of the batch offset failed (errno=%d) — "
               "offset not re-mappable\n", errno);
    } else {
        printf("i915probe: batch object: one map wrote 0x%08x, a second map "
               "reads 0x%08x\n", MI_BATCH_BUFFER_END, ((volatile uint32_t *)q)[0]);
        munmap(q, 4096);
    }

    struct drm_i915_gem_exec_object2 eo;
    memset(&eo, 0, sizeof(eo));
    eo.handle = c.handle;
    eo.offset = 0x100000;                    /* softpin graphics address in the VM */
    eo.flags  = EXEC_OBJECT_PINNED;

    struct drm_i915_gem_execbuffer2 eb;
    memset(&eb, 0, sizeof(eb));
    eb.buffers_ptr        = (uint64_t)(uintptr_t)&eo;
    eb.buffer_count       = 1;
    eb.batch_start_offset = 0;
    eb.batch_len          = 8;
    eb.flags  = I915_EXEC_RENDER | I915_EXEC_NO_RELOC | I915_EXEC_BATCH_FIRST;
    eb.rsvd1  = ctx_id;

    /* CactLibC's ioctl() returns the raw syscall value and does NOT set errno,
     * so a failure shows up as a negative return, not as errno. */
    long r = ioctl(fd, DRM_IOCTL_I915_GEM_EXECBUFFER2, &eb);
    if (r != 0) {
        printf("i915probe: GEM_EXECBUFFER2 failed: ret=%ld (see dmesg: "
               "\"i915: execbuf: ...\")\n", r);
        return 1;
    }
    printf("i915probe: GEM_EXECBUFFER2 ok (batch at 0x%lx ran, seqno waited)\n",
           (unsigned long)eo.offset);
    return 0;
}

/* GEM_VM_CREATE, then bind a context to it through the SETPARAM(VM) extension
 * chain — the two things a real client (iris/anv) does before submitting, and
 * the path that allocates and frees the per-process page tables.  Returns 0 on
 * success, non-zero (the process exit code) on the first failure. */
static int probe_vm_and_context(int fd, int cycle) {
    struct drm_i915_gem_vm_control vm;
    memset(&vm, 0, sizeof(vm));
    if (ioctl(fd, DRM_IOCTL_I915_GEM_VM_CREATE, &vm) != 0)
        return fail("GEM_VM_CREATE");
    printf("i915probe: [%d] GEM_VM_CREATE -> vm_id %u (page tables allocated)\n",
           cycle, vm.vm_id);

    /* The extension chain the driver walks: a leading context-create struct,
     * then the user-extension link, then the SETPARAM payload (contiguous, as
     * the driver reads it at ext + sizeof(i915_user_extension)). */
    struct {
        struct drm_i915_gem_context_create_ext cre;
        struct i915_user_extension             ue;
        struct drm_i915_gem_context_param      sp;
    } chain;
    memset(&chain, 0, sizeof(chain));
    chain.cre.flags = I915_CONTEXT_CREATE_FLAGS_USE_EXTENSIONS;
    chain.cre.extensions = (uint64_t)(uintptr_t)&chain.ue;
    chain.ue.next_extension = 0;
    chain.ue.name = I915_CONTEXT_CREATE_EXT_SETPARAM;
    chain.sp.ctx_id = 0;
    chain.sp.size = 0;                       /* value is the VM id itself */
    chain.sp.param = I915_CONTEXT_PARAM_VM;
    chain.sp.value = vm.vm_id;

    if (ioctl(fd, DRM_IOCTL_I915_GEM_CONTEXT_CREATE, &chain.cre) != 0)
        return fail("GEM_CONTEXT_CREATE(ext)");
    printf("i915probe: [%d] GEM_CONTEXT_CREATE -> ctx_id %u bound to vm %u\n",
           cycle, chain.cre.ctx_id, vm.vm_id);

    int rc = probe_submit(fd, chain.cre.ctx_id);
    if (rc)
        return rc;

    struct drm_i915_gem_context_destroy cd;
    memset(&cd, 0, sizeof(cd));
    cd.ctx_id = chain.cre.ctx_id;
    if (ioctl(fd, DRM_IOCTL_I915_GEM_CONTEXT_DESTROY, &cd) != 0)
        return fail("GEM_CONTEXT_DESTROY");
    printf("i915probe: [%d] GEM_CONTEXT_DESTROY ok\n", cycle);
    if (ioctl(fd, DRM_IOCTL_I915_GEM_VM_DESTROY, &vm) != 0)
        return fail("GEM_VM_DESTROY");
    printf("i915probe: [%d] GEM_VM_DESTROY ok (page tables freed)\n", cycle);
    return 0;
}

int main(void) {
    int fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0) {
        printf("i915probe: open /dev/dri/card0: errno=%d (modload i915.cctk first?)\n",
               errno);
        return 1;
    }
    printf("i915probe: opened /dev/dri/card0\n");
    printf("i915probe: (check dmesg for \"i915: GT up ...\" — the render bring-up)\n");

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

    /* GETPARAM — chip identification plus the feature flags the command path
     * keys off. */
    {
        static const struct { int32_t param; const char *name; } params[] = {
            { I915_PARAM_CHIPSET_ID,       "CHIPSET_ID" },
            { I915_PARAM_REVISION,         "REVISION" },
            { I915_PARAM_HAS_EXECBUF2,     "HAS_EXECBUF2" },
            { I915_PARAM_HAS_EXEC_SOFTPIN, "HAS_EXEC_SOFTPIN" },
        };
        for (unsigned i = 0; i < sizeof(params) / sizeof(params[0]); i++) {
            int32_t val = 0;
            struct drm_i915_getparam gp;
            gp.param = params[i].param;
            gp.pad = 0;
            gp.value = &val;
            if (ioctl(fd, DRM_IOCTL_I915_GETPARAM, &gp) != 0)
                return fail("GETPARAM");
            printf("i915probe: %-18s = %d (0x%x)\n", params[i].name, val,
                   (unsigned)val);
        }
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

    /* GEM_CREATE + GEM_MMAP_OFFSET + mmap, then GEM_WAIT — a buffer a bufmgr
     * would allocate, and the "is it idle" query. */
    uint32_t bo_handle = 0;
    {
        struct drm_i915_gem_create c;
        struct drm_i915_gem_mmap_offset mo;
        memset(&c, 0, sizeof(c));
        c.size = 4096;
        if (ioctl(fd, DRM_IOCTL_I915_GEM_CREATE, &c) != 0)
            return fail("GEM_CREATE");
        bo_handle = c.handle;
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

    /* GEM_CREATE_EXT — the allocation path iris_bufmgr prefers.  No extension
     * is offered (this GPU has only system memory), so a plain one must work. */
    {
        struct drm_i915_gem_create_ext ce;
        memset(&ce, 0, sizeof(ce));
        ce.size = 4096;
        if (ioctl(fd, DRM_IOCTL_I915_GEM_CREATE_EXT, &ce) != 0)
            return fail("GEM_CREATE_EXT");
        printf("i915probe: GEM_CREATE_EXT -> handle %u, size %lu\n", ce.handle,
               (unsigned long)ce.size);
    }

    /* GEM_WAIT — object has never been submitted, so it reports idle at once. */
    {
        struct drm_i915_gem_wait w;
        memset(&w, 0, sizeof(w));
        w.bo_handle = bo_handle;
        w.timeout_ns = -1;               /* wait forever (nothing to wait for) */
        if (ioctl(fd, DRM_IOCTL_I915_GEM_WAIT, &w) != 0)
            return fail("GEM_WAIT");
        printf("i915probe: GEM_WAIT ok (object idle)\n");
    }

    /* VM + context, twice: the second pass proves the page-table / GGTT slots
     * from the first were released and can be reused. */
    for (int cycle = 1; cycle <= 2; cycle++) {
        int rc = probe_vm_and_context(fd, cycle);
        if (rc)
            return rc;
    }

    close(fd);
    printf("i915probe: all steps passed\n");
    return 0;
}
