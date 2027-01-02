#include "bench.h"

#include "bench_fs.h"
#include "bench_memory.h"
#include "output.h"
#include "timing.h"
#include "ui.h"

#include <ctype.h>
#include <mint/osbind.h>
#include <stdio.h>
#include <string.h>

/*
 * Atari ST system variables in protected low RAM ($0000-$07FF):
 * - _sysbase (0x4f2) points to the OSHEADER structure and has been initialized
 *   on both cold and warm resets since TOS 1.00. Its second 16-bit word
 *   (offset +2) is os_version (e.g. 0x0104 for TOS 1.04, 0x0106 for TOS 1.06).
 * - _p_cookies (0x5a0) points to the "cookie jar": a table of 4-character
 *   ASCII tags used by TOS 1.06+, EmuTOS, MagiC, and FreeMiNT to advertise
 *   features. Stock TOS 1.00-1.04 predate the cookie jar and do not clear
 *   0x5a0 on warm reset, so we only dereference _p_cookies when os_version or
 *   GEMDOS Sversion() confirms a cookie-aware environment.
 */
#define SYSBASE_PTR_ADDR 0x4f2UL
#define TOS_VERSION_1_00 0x0100U
#define TOS_VERSION_1_06 0x0106U
#define GEMDOS_VERSION_0_15 0x0015U
#define COOKIE_JAR_PTR_ADDR 0x5a0UL
#define COOKIE_MAGX 0x4d616758UL /* "MagX" in big-endian ASCII (MagiC OS) */
#define COOKIE_MINT 0x4d694e54UL /* "MiNT" in big-endian ASCII (FreeMiNT) */
#define COOKIE_JAR_MAX_ENTRIES 1024U

/*
 * Static registry of all implemented benchmark cases.
 * Adding a new benchmark only requires registering an entry here; the
 * orchestrator handles filtering, progress updates, result collection, and
 * final report generation automatically.
 */
static const struct bench_case bench_registry[] = {
    {
        "mem.immediate",
        BENCH_SUBSYS_MEMORY,
        "Immediate Malloc(32)/Mfree pairs",
        BENCH_FLAG_NONE,
        bench_memory_immediate_pairs
    },
    {
        "mem.batch",
        BENCH_SUBSYS_MEMORY,
        "FIFO and LIFO batch Malloc/Mfree",
        BENCH_FLAG_NONE,
        bench_memory_batch_fifo_lifo
    },
    {
        "mem.random",
        BENCH_SUBSYS_MEMORY,
        "Deterministic randomized Malloc/Mfree",
        BENCH_FLAG_NONE,
        bench_memory_randomized
    },
    {
        "mem.fragment",
        BENCH_SUBSYS_MEMORY,
        "Fragmented heap allocation probes",
        BENCH_FLAG_NONE,
        bench_memory_fragmented_heap
    },
    {
        "mem.query",
        BENCH_SUBSYS_MEMORY,
        "Malloc(-1) query latency vs. holes",
        BENCH_FLAG_NONE,
        bench_memory_malloc_query
    },
    {
        "mem.largest",
        BENCH_SUBSYS_MEMORY,
        "Largest free block after fragmentation",
        BENCH_FLAG_NONE,
        bench_memory_largest_after_fragmentation
    },
    {
        "mem.maxlive",
        BENCH_SUBSYS_MEMORY,
        "Maximum simultaneously live blocks",
        BENCH_FLAG_NONE,
        bench_memory_max_live_blocks
    },
    {
        "mem.mshrink",
        BENCH_SUBSYS_MEMORY,
        "Malloc/Mshrink/Mfree block shrinking",
        BENCH_FLAG_NONE,
        bench_memory_mshrink
    },
    {
        "fs.fopen",
        BENCH_SUBSYS_FILESYSTEM,
        "Fopen/Fclose read-only pairs",
        BENCH_FLAG_NEEDS_DISK,
        bench_fs_fopen_close
    },
    {
        "fs.fcreate",
        BENCH_SUBSYS_FILESYSTEM,
        "Fcreate/Fdelete small files",
        BENCH_FLAG_NEEDS_DISK,
        bench_fs_create_delete
    },
    {
        "fs.io",
        BENCH_SUBSYS_FILESYSTEM,
        "Fread/Fwrite sequential and random I/O",
        BENCH_FLAG_NEEDS_DISK,
        bench_fs_read_write
    },
    {
        "fs.fseek",
        BENCH_SUBSYS_FILESYSTEM,
        "Fseek latency in large files",
        BENCH_FLAG_NEEDS_DISK,
        bench_fs_fseek
    },
    {
        "fs.fsfirst",
        BENCH_SUBSYS_FILESYSTEM,
        "Fsfirst/Fsnext directory enumeration",
        BENCH_FLAG_NEEDS_DISK,
        bench_fs_fsfirst
    },
    {
        "fs.dcreate",
        BENCH_SUBSYS_FILESYSTEM,
        "Dcreate/Ddelete directory operations",
        BENCH_FLAG_NEEDS_DISK,
        bench_fs_dcreate
    }
};

#define BENCH_REGISTRY_COUNT \
    (sizeof(bench_registry) / sizeof(bench_registry[0]))

static int str_eq_nocase(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

/*
 * Read OSHEADER.os_version via _sysbase (0x4f2) in 68000 Supervisor Mode.
 * Low RAM ($0000-$07FF) is hardware-protected against User Mode access on the
 * Atari ST; reading 0x4f2 directly from normal C code causes a Bus Error.
 */
static long read_os_version_supervisor(void)
{
    uintptr_t sysbase_addr = *(volatile uintptr_t *)SYSBASE_PTR_ADDR;
    const volatile uint16_t *os_header;

    /*
     * On the Motorola 68000, reading a 16-bit word from an odd memory address
     * triggers a hardware Address Error exception.
     */
    if (sysbase_addr == 0U || (sysbase_addr & 1U) != 0U) {
        return -1L;
    }
    os_header = (const volatile uint16_t *)sysbase_addr;
    /* os_header[0] is os_entry (branch); os_header[1] is os_version. */
    return (long)os_header[1];
}

/*
 * Scan the Atari cookie jar in 68000 Supervisor Mode (called via Supexec).
 * Call ONLY after confirming a cookie-aware environment (TOS 1.06+, EmuTOS,
 * MagiC, or FreeMiNT) because stock TOS 1.00-1.04 do not clear _p_cookies on
 * warm reset.
 */
static long scan_cookie_jar_supervisor(void)
{
    uintptr_t jar_addr = *(volatile uintptr_t *)COOKIE_JAR_PTR_ADDR;
    const volatile uint32_t *jar;
    unsigned int entries = 0;
    int saw_magx = 0;

    if (jar_addr == 0U) {
        return (long)BENCH_KERNEL_TOS;
    }
    if ((jar_addr & 1U) != 0U) {
        return (long)BENCH_KERNEL_UNKNOWN;
    }

    jar = (const volatile uint32_t *)jar_addr;
    while (entries < COOKIE_JAR_MAX_ENTRIES && jar[0] != 0UL) {
        uint32_t tag = jar[0];

        if (tag == COOKIE_MINT) {
            return (long)BENCH_KERNEL_MINT;
        }
        if (tag == COOKIE_MAGX) {
            saw_magx = 1;
        }
        jar += 2;
        ++entries;
    }

    if (entries == COOKIE_JAR_MAX_ENTRIES && jar[0] != 0UL) {
        return (long)BENCH_KERNEL_UNKNOWN;
    }

    return (long)(saw_magx ? BENCH_KERNEL_MAGIC : BENCH_KERNEL_TOS);
}

const char *bench_subsystem_name(enum bench_subsystem subsys)
{
    switch (subsys) {
    case BENCH_SUBSYS_MEMORY:
        return "GEMDOS memory";
    case BENCH_SUBSYS_FILESYSTEM:
        return "GEMDOS filesystem";
    case BENCH_SUBSYS_PROCESS:
        return "GEMDOS process";
    case BENCH_SUBSYS_SYSCALL:
        return "GEMDOS syscall";
    case BENCH_SUBSYS_BIOS:
        return "BIOS";
    case BENCH_SUBSYS_XBIOS:
        return "XBIOS";
    case BENCH_SUBSYS_VDI:
        return "VDI";
    case BENCH_SUBSYS_AES:
        return "AES";
    default:
        return "Other";
    }
}

const char *bench_subsystem_key(enum bench_subsystem subsys)
{
    switch (subsys) {
    case BENCH_SUBSYS_MEMORY:
        return "memory";
    case BENCH_SUBSYS_FILESYSTEM:
        return "fs";
    case BENCH_SUBSYS_PROCESS:
        return "process";
    case BENCH_SUBSYS_SYSCALL:
        return "syscall";
    case BENCH_SUBSYS_BIOS:
        return "bios";
    case BENCH_SUBSYS_XBIOS:
        return "xbios";
    case BENCH_SUBSYS_VDI:
        return "vdi";
    case BENCH_SUBSYS_AES:
        return "aes";
    default:
        return "other";
    }
}

static int suite_matches(const char *suite_filter, enum bench_subsystem subsys)
{
    if (suite_filter == NULL || suite_filter[0] == '\0' ||
        str_eq_nocase(suite_filter, "all")) {
        return 1;
    }
    if (str_eq_nocase(suite_filter, bench_subsystem_key(subsys))) {
        return 1;
    }
    /* Friendly short aliases for command-line convenience. */
    if (subsys == BENCH_SUBSYS_MEMORY && str_eq_nocase(suite_filter, "mem")) {
        return 1;
    }
    if (subsys == BENCH_SUBSYS_FILESYSTEM &&
        str_eq_nocase(suite_filter, "filesystem")) {
        return 1;
    }
    return 0;
}

static int case_matches_filter(const struct bench_case *bc,
                               const struct bench_filter *filter)
{
    if (filter == NULL) {
        return 1;
    }
    if (filter->only[0] != '\0') {
        return str_eq_nocase(bc->id, filter->only);
    }
    return suite_matches(filter->suite, bc->subsystem);
}

void bench_detect_env(struct bench_env *env, int gem_active)
{
    unsigned short raw_ver;
    unsigned int gemdos_ordered;
    long os_version_raw;

    memset(env, 0, sizeof(*env));
    env->gem_active = gem_active;

    /*
     * GEMDOS Sversion() returns major in the low byte and minor in the high
     * byte (for example, GEMDOS 0.20 returns 0x2000). Reordering into
     * (major << 8) | minor lets us compare versions numerically.
     */
    raw_ver = (unsigned short)Sversion();
    env->gemdos_raw = raw_ver;
    env->gemdos_major = raw_ver & 0xffU;
    env->gemdos_minor = (raw_ver >> 8) & 0xffU;
    gemdos_ordered = (env->gemdos_major << 8) | env->gemdos_minor;

    os_version_raw = Supexec(read_os_version_supervisor);
    if (os_version_raw < 0) {
        env->os_version_valid = 0;
        env->kernel_kind = BENCH_KERNEL_UNKNOWN;
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s", "unknown");
        return;
    }

    env->os_version = (unsigned int)os_version_raw;
    env->os_version_valid = 1;

    if (env->os_version >= TOS_VERSION_1_00 &&
        env->os_version < TOS_VERSION_1_06 &&
        gemdos_ordered <= GEMDOS_VERSION_0_15) {
        env->kernel_kind = BENCH_KERNEL_TOS_EARLY;
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s",
                 "TOS 1.00-1.04");
        return;
    }

    if (env->os_version < TOS_VERSION_1_06 &&
        gemdos_ordered <= GEMDOS_VERSION_0_15) {
        env->kernel_kind = BENCH_KERNEL_UNKNOWN;
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s", "unknown");
        return;
    }

    env->kernel_kind =
        (enum bench_kernel_kind)Supexec(scan_cookie_jar_supervisor);
    switch (env->kernel_kind) {
    case BENCH_KERNEL_MAGIC:
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s", "MagiC");
        break;
    case BENCH_KERNEL_MINT:
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s", "MiNT");
        break;
    case BENCH_KERNEL_TOS:
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s",
                 "TOS/EmuTOS");
        break;
    case BENCH_KERNEL_UNKNOWN:
    default:
        env->kernel_kind = BENCH_KERNEL_UNKNOWN;
        snprintf(env->kernel_name, sizeof(env->kernel_name), "%s", "unknown");
        break;
    }
}

void bench_list_cases(void)
{
    size_t i;

    output_puts("Available TOSter benchmarks:");
    for (i = 0; i < BENCH_REGISTRY_COUNT; ++i) {
        const struct bench_case *bc = &bench_registry[i];

        output_printf("  %-14s [%-7s] %s",
                      bc->id, bench_subsystem_key(bc->subsystem), bc->title);
    }
}

int bench_filter_has_matches(const struct bench_filter *filter)
{
    size_t i;

    for (i = 0; i < BENCH_REGISTRY_COUNT; ++i) {
        if (case_matches_filter(&bench_registry[i], filter)) {
            return 1;
        }
    }
    return 0;
}

static struct bench_result *alloc_result_slot(struct bench_ctx *ctx,
                                              enum bench_subsystem subsys,
                                              const char *label,
                                              enum bench_status status,
                                              const char *note)
{
    struct bench_result *res;

    if (ctx == NULL || ctx->report == NULL) {
        return NULL;
    }
    if (ctx->report->result_count >= BENCH_MAX_RESULTS) {
        ctx->report->truncated = 1;
        return NULL;
    }

    res = &ctx->report->results[ctx->report->result_count++];
    memset(res, 0, sizeof(*res));
    res->subsystem = subsys;
    res->status = status;
    snprintf(res->label, sizeof(res->label), "%s",
             label != NULL ? label : "");
    if (note != NULL && note[0] != '\0') {
        snprintf(res->note, sizeof(res->note), "%s", note);
    }
    return res;
}

void bench_record_rate(struct bench_ctx *ctx, enum bench_subsystem subsys,
                       const char *label, uint32_t ticks,
                       unsigned long operations, const char *rate_unit,
                       enum bench_status status, const char *note)
{
    struct bench_result *res =
        alloc_result_slot(ctx, subsys, label, status, note);

    if (res == NULL) {
        return;
    }
    res->metric_kind = BENCH_METRIC_RATE_US;
    res->ticks = ticks;
    res->primary_value = operations;
    res->computed_value = timing_us_per_op(ticks, operations);
    snprintf(res->unit, sizeof(res->unit), "%s",
             rate_unit != NULL ? rate_unit : "op");
}

void bench_record_throughput(struct bench_ctx *ctx,
                             enum bench_subsystem subsys, const char *label,
                             uint32_t ticks, unsigned long bytes,
                             enum bench_status status, const char *note)
{
    struct bench_result *res =
        alloc_result_slot(ctx, subsys, label, status, note);

    if (res == NULL) {
        return;
    }
    res->metric_kind = BENCH_METRIC_THROUGHPUT_KBS;
    res->ticks = ticks;
    res->primary_value = bytes;
    res->computed_value = timing_kb_per_sec(ticks, bytes);
    snprintf(res->unit, sizeof(res->unit), "%s", "KB/s");
}

void bench_record_count(struct bench_ctx *ctx, enum bench_subsystem subsys,
                        const char *label, unsigned long count,
                        const char *unit, enum bench_status status,
                        const char *note)
{
    struct bench_result *res =
        alloc_result_slot(ctx, subsys, label, status, note);

    if (res == NULL) {
        return;
    }
    res->metric_kind = BENCH_METRIC_COUNT;
    res->primary_value = count;
    res->computed_value = count;
    snprintf(res->unit, sizeof(res->unit), "%s",
             unit != NULL ? unit : "");
}

void bench_record_bytes(struct bench_ctx *ctx, enum bench_subsystem subsys,
                        const char *label, unsigned long bytes,
                        enum bench_status status, const char *note)
{
    struct bench_result *res =
        alloc_result_slot(ctx, subsys, label, status, note);

    if (res == NULL) {
        return;
    }
    res->metric_kind = BENCH_METRIC_BYTES;
    res->primary_value = bytes;
    res->computed_value = bytes;
    snprintf(res->unit, sizeof(res->unit), "%s", "B");
}

void bench_record_skip(struct bench_ctx *ctx, enum bench_subsystem subsys,
                       const char *label, const char *reason)
{
    struct bench_result *res =
        alloc_result_slot(ctx, subsys, label, BENCH_STATUS_SKIP, reason);

    if (res != NULL) {
        res->metric_kind = BENCH_METRIC_NONE;
    }
}

void bench_record_fail(struct bench_ctx *ctx, enum bench_subsystem subsys,
                       const char *label, const char *reason)
{
    struct bench_result *res =
        alloc_result_slot(ctx, subsys, label, BENCH_STATUS_FAIL, reason);

    if (res != NULL) {
        res->metric_kind = BENCH_METRIC_NONE;
    }
}

#define SCRATCH_SUBDIR_NAME "TOSTER.TMP"
/* Reserve space for "\\8CHARFIL.EXT" plus NUL inside BENCH_PATH_MAX. */
#define SCRATCH_FILENAME_RESERVE 16U

/*
 * Resolve the scratch directory for disk-backed benchmarks (BENCH_FLAG_NEEDS_DISK).
 *
 * - If the user passed --scratch <dir> (or scratch=<dir> in TOSTER.CFG), we
 *   place TOSTER.TMP inside that directory and allow any drive (including
 *   floppies if explicitly requested).
 * - Otherwise we inspect GEMDOS Dgetdrv() / Dgetpath() for the current working
 *   directory: hard disks (drive >= 2, i.e. C: and up) default to
 *   <cwd>\TOSTER.TMP, while floppies (A:/B:) skip disk benchmarks by default
 *   to avoid grinding slow or small floppy media unexpectedly.
 */
static void resolve_scratch_dir(struct bench_env *env,
                                const struct bench_filter *filter)
{
    int current_drv = (int)Dgetdrv();
    const char *explicit_base =
        (filter != NULL && filter->scratch_base[0] != '\0')
        ? filter->scratch_base
        : NULL;

    env->scratch_dir[0] = '\0';
    env->scratch_drive = '\0';
    env->scratch_explicit = 0;
    env->scratch_is_floppy = 0;
    env->scratch_ready = 0;

    if (explicit_base != NULL) {
        char base[BENCH_PATH_MAX];
        size_t len = strlen(explicit_base);
        int drv = current_drv;
        int written;

        env->scratch_explicit = 1;
        if (len >= sizeof(base)) {
            return;
        }
        memcpy(base, explicit_base, len + 1U);

        if (len >= 2U && isalpha((unsigned char)base[0]) && base[1] == ':') {
            drv = toupper((unsigned char)base[0]) - 'A';
        }
        if (drv >= 0 && drv < 26) {
            env->scratch_drive = (char)('A' + drv);
            env->scratch_is_floppy = (drv < 2);
        }

        while (len > 0U && (base[len - 1U] == '\\' || base[len - 1U] == '/')) {
            base[--len] = '\0';
        }

        if (len == 0U) {
            written = snprintf(env->scratch_dir, sizeof(env->scratch_dir),
                               "\\%s", SCRATCH_SUBDIR_NAME);
        } else {
            written = snprintf(env->scratch_dir, sizeof(env->scratch_dir),
                               "%s\\%s", base, SCRATCH_SUBDIR_NAME);
        }

        if (written > 0 &&
            (size_t)written + SCRATCH_FILENAME_RESERVE <
                sizeof(env->scratch_dir)) {
            env->scratch_ready = 1;
        } else {
            env->scratch_dir[0] = '\0';
        }
        return;
    }

    if (current_drv < 0 || current_drv >= 26) {
        return;
    }
    env->scratch_drive = (char)('A' + current_drv);
    if (current_drv < 2) {
        env->scratch_is_floppy = 1;
        return;
    }

    {
        /*
         * GEMDOS Dgetpath(buf, 0) fills buf with the current directory on the
         * default drive: "" at the root directory, or "\\SUBDIR" otherwise.
         */
        char cwd[128];
        size_t cwd_len;
        int written;

        memset(cwd, 0, sizeof(cwd));
        if (Dgetpath(cwd, 0) != 0L) {
            return;
        }
        cwd[sizeof(cwd) - 1U] = '\0';
        cwd_len = strlen(cwd);
        while (cwd_len > 0U &&
               (cwd[cwd_len - 1U] == '\\' || cwd[cwd_len - 1U] == '/')) {
            cwd[--cwd_len] = '\0';
        }

        if (cwd_len == 0U) {
            written = snprintf(env->scratch_dir, sizeof(env->scratch_dir),
                               "%c:\\%s", env->scratch_drive,
                               SCRATCH_SUBDIR_NAME);
        } else if (cwd[0] == '\\') {
            written = snprintf(env->scratch_dir, sizeof(env->scratch_dir),
                               "%c:%s\\%s", env->scratch_drive, cwd,
                               SCRATCH_SUBDIR_NAME);
        } else {
            written = snprintf(env->scratch_dir, sizeof(env->scratch_dir),
                               "%c:\\%s\\%s", env->scratch_drive, cwd,
                               SCRATCH_SUBDIR_NAME);
        }

        if (written > 0 &&
            (size_t)written + SCRATCH_FILENAME_RESERVE <
                sizeof(env->scratch_dir)) {
            env->scratch_ready = 1;
        } else {
            env->scratch_dir[0] = '\0';
        }
    }
}

int bench_run(const struct bench_filter *filter, int gem_active,
              struct bench_report *report)
{
    struct bench_ctx ctx;
    size_t i;
    unsigned int selected = 0;
    unsigned int current = 0;
    int safe_to_continue = 1;
    int any_disk_selected = 0;

    memset(report, 0, sizeof(*report));
    bench_detect_env(&report->env, gem_active);
    resolve_scratch_dir(&report->env, filter);

    ctx.report = report;

    for (i = 0; i < BENCH_REGISTRY_COUNT; ++i) {
        if (case_matches_filter(&bench_registry[i], filter)) {
            ++selected;
            if ((bench_registry[i].flags & BENCH_FLAG_NEEDS_DISK) != 0U) {
                any_disk_selected = 1;
            }
        }
    }
    report->cases_selected = selected;

    output_printf("GEMDOS version: %u.%02x (raw 0x%04x); "
                  "timer: _hz_200, 200 Hz (5 ms/tick)",
                  report->env.gemdos_major, report->env.gemdos_minor,
                  (unsigned int)report->env.gemdos_raw);

    if (any_disk_selected) {
        if (report->env.scratch_ready) {
            output_printf("Disk scratch directory: %s (drive %c:)",
                          report->env.scratch_dir,
                          report->env.scratch_drive != '\0'
                              ? report->env.scratch_drive
                              : '?');
        } else if (report->env.scratch_is_floppy) {
            output_printf("Disk scratch directory: skipped on floppy drive %c: "
                          "(use --scratch to override)",
                          report->env.scratch_drive);
        } else {
            output_puts("Disk scratch directory: unavailable (path too long or "
                        "invalid)");
        }
    }

    report->env.initial_largest_block = Malloc(-1L);
    if (report->env.initial_largest_block < 0) {
        output_printf("Largest free block before tests: query failed (%ld)",
                      report->env.initial_largest_block);
    } else {
        output_printf("Largest free block before tests: %ld bytes",
                      report->env.initial_largest_block);
    }

    if (selected == 0U) {
        output_puts("No benchmarks matched the requested filter.");
        return 1;
    }

    for (i = 0; i < BENCH_REGISTRY_COUNT; ++i) {
        const struct bench_case *bc = &bench_registry[i];
        char status_line[96];

        if (!case_matches_filter(bc, filter)) {
            continue;
        }
        ++current;

        if ((bc->flags & BENCH_FLAG_NEEDS_GEM) != 0U && !gem_active) {
            output_printf("Skipping %s: requires active GEM/AES.", bc->title);
            bench_record_skip(&ctx, bc->subsystem, bc->title, "no GEM/AES");
            ++report->cases_skipped;
            continue;
        }

        if ((bc->flags & BENCH_FLAG_NEEDS_DISK) != 0U &&
            !report->env.scratch_ready) {
            const char *reason = report->env.scratch_is_floppy
                ? "floppy drive (use --scratch)"
                : "scratch path unavailable";

            output_printf("Skipping %s: %s.", bc->title, reason);
            bench_record_skip(&ctx, bc->subsystem, bc->title, reason);
            ++report->cases_skipped;
            continue;
        }

        snprintf(status_line, sizeof(status_line),
                 "TOSter | [%u/%u] %s...", current, selected, bc->title);
        ui_set_status(status_line);

        ++report->cases_run;
        if (!bc->run(&ctx)) {
            ++report->cases_failed;
            report->aborted = 1;
            safe_to_continue = 0;
            output_puts("Stopping remaining tests because memory cleanup failed.");
            break;
        }
    }

    report->env.final_largest_block = Malloc(-1L);
    report->env.heap_checked = 1;
    if (report->env.final_largest_block < 0) {
        output_printf("Largest free block after all tests: query failed (%ld)",
                      report->env.final_largest_block);
    } else {
        output_printf("Largest free block after all tests: %ld bytes",
                      report->env.final_largest_block);
        if (report->env.initial_largest_block >= 0) {
            report->env.heap_restored =
                (report->env.final_largest_block ==
                 report->env.initial_largest_block);
            output_printf("Heap restored to starting largest block: %s",
                          report->env.heap_restored ? "yes" : "no");
        }
    }

    return safe_to_continue;
}
