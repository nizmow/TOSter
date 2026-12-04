#ifndef TOSTER_BENCH_H
#define TOSTER_BENCH_H

#include <stddef.h>
#include <stdint.h>

/*
 * Fixed upper bounds keep all orchestrator state and collected results in
 * static memory (.bss) with zero dynamic Malloc() calls. That guarantees the
 * runner itself never perturbs GEMDOS heap layout during memory benchmarks.
 */
#define BENCH_MAX_RESULTS 64U
#define BENCH_LABEL_MAX 48U
#define BENCH_UNIT_MAX 16U
#define BENCH_NOTE_MAX 48U
#define BENCH_FILTER_MAX 32U
#define BENCH_KERNEL_NAME_MAX 24U
#define BENCH_PATH_MAX 96U
#define BENCH_SCRATCH_BASE_MAX 64U

enum bench_subsystem {
    BENCH_SUBSYS_MEMORY = 0,
    BENCH_SUBSYS_FILESYSTEM,
    BENCH_SUBSYS_PROCESS,
    BENCH_SUBSYS_SYSCALL,
    BENCH_SUBSYS_BIOS,
    BENCH_SUBSYS_XBIOS,
    BENCH_SUBSYS_VDI,
    BENCH_SUBSYS_AES
};

/*
 * Flags describe runtime requirements so the orchestrator can skip or guard
 * tests cleanly (for example, skipping VDI/AES tests when running without GEM
 * or holding back destructive disk tests unless explicitly enabled).
 */
#define BENCH_FLAG_NONE        0U
#define BENCH_FLAG_NEEDS_GEM   (1U << 0)
#define BENCH_FLAG_NEEDS_DISK  (1U << 1)
#define BENCH_FLAG_DESTRUCTIVE (1U << 2)

enum bench_status {
    BENCH_STATUS_PASS = 0,
    BENCH_STATUS_SKIP,
    BENCH_STATUS_FAIL
};

enum bench_metric_kind {
    BENCH_METRIC_NONE = 0,
    BENCH_METRIC_RATE_US,
    BENCH_METRIC_THROUGHPUT_KBS,
    BENCH_METRIC_COUNT,
    BENCH_METRIC_BYTES
};

enum bench_kernel_kind {
    BENCH_KERNEL_UNKNOWN = 0,
    BENCH_KERNEL_TOS_EARLY, /* Stock TOS 1.00-1.04 (no reset-safe cookie jar) */
    BENCH_KERNEL_TOS,       /* TOS 1.06+/2.x/3.x/4.x or EmuTOS */
    BENCH_KERNEL_MAGIC,     /* MagiC ('MagX' cookie) */
    BENCH_KERNEL_MINT       /* FreeMiNT ('MiNT' cookie) */
};

struct bench_env {
    unsigned int gemdos_major;
    unsigned int gemdos_minor;
    unsigned short gemdos_raw;
    unsigned int os_version;
    int os_version_valid;
    enum bench_kernel_kind kernel_kind;
    char kernel_name[BENCH_KERNEL_NAME_MAX];
    int gem_active;
    long initial_largest_block;
    long final_largest_block;
    int heap_checked;
    int heap_restored;
    char scratch_dir[BENCH_PATH_MAX];
    char scratch_drive;
    int scratch_explicit;
    int scratch_is_floppy;
    int scratch_ready;
};

struct bench_result {
    enum bench_subsystem subsystem;
    enum bench_status status;
    enum bench_metric_kind metric_kind;
    char label[BENCH_LABEL_MAX];
    char unit[BENCH_UNIT_MAX];
    char note[BENCH_NOTE_MAX];
    uint32_t ticks;
    unsigned long primary_value;
    unsigned long computed_value;
};

struct bench_filter {
    char suite[BENCH_FILTER_MAX];
    char only[BENCH_FILTER_MAX];
    char scratch_base[BENCH_SCRATCH_BASE_MAX];
};

struct bench_report {
    struct bench_env env;
    struct bench_result results[BENCH_MAX_RESULTS];
    unsigned int result_count;
    int truncated;
    unsigned int cases_selected;
    unsigned int cases_run;
    unsigned int cases_skipped;
    unsigned int cases_failed;
    int aborted;
};

struct bench_ctx {
    struct bench_report *report;
};

/*
 * Each registered benchmark case returns non-zero when it is safe to continue
 * running subsequent cases, or 0 if an unrecoverable cleanup error occurred
 * (such as leaked blocks that would skew later memory measurements).
 */
typedef int (*bench_case_fn)(struct bench_ctx *ctx);

struct bench_case {
    const char *id;
    enum bench_subsystem subsystem;
    const char *title;
    unsigned int flags;
    bench_case_fn run;
};

const char *bench_subsystem_name(enum bench_subsystem subsys);
const char *bench_subsystem_key(enum bench_subsystem subsys);

void bench_detect_env(struct bench_env *env, int gem_active);
void bench_list_cases(void);
int bench_filter_has_matches(const struct bench_filter *filter);

int bench_run(const struct bench_filter *filter, int gem_active,
              struct bench_report *report);

/* Structured result recording helpers called by individual benchmarks. */
void bench_record_rate(struct bench_ctx *ctx, enum bench_subsystem subsys,
                       const char *label, uint32_t ticks,
                       unsigned long operations, const char *rate_unit,
                       enum bench_status status, const char *note);
void bench_record_throughput(struct bench_ctx *ctx,
                             enum bench_subsystem subsys, const char *label,
                             uint32_t ticks, unsigned long bytes,
                             enum bench_status status, const char *note);
void bench_record_count(struct bench_ctx *ctx, enum bench_subsystem subsys,
                        const char *label, unsigned long count,
                        const char *unit, enum bench_status status,
                        const char *note);
void bench_record_bytes(struct bench_ctx *ctx, enum bench_subsystem subsys,
                        const char *label, unsigned long bytes,
                        enum bench_status status, const char *note);
void bench_record_skip(struct bench_ctx *ctx, enum bench_subsystem subsys,
                       const char *label, const char *reason);
void bench_record_fail(struct bench_ctx *ctx, enum bench_subsystem subsys,
                       const char *label, const char *reason);

#endif
