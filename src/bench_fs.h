#ifndef TOSTER_BENCH_FS_H
#define TOSTER_BENCH_FS_H

#include "bench.h"

int bench_fs_fopen_close(struct bench_ctx *ctx);
int bench_fs_create_delete(struct bench_ctx *ctx);
int bench_fs_read_write(struct bench_ctx *ctx);
int bench_fs_fseek(struct bench_ctx *ctx);
int bench_fs_fsfirst(struct bench_ctx *ctx);
int bench_fs_dcreate(struct bench_ctx *ctx);

#endif
