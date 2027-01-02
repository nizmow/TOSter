#ifndef TOSTER_BENCH_MEMORY_H
#define TOSTER_BENCH_MEMORY_H

#include "bench.h"

int bench_memory_immediate_pairs(struct bench_ctx *ctx);
int bench_memory_batch_fifo_lifo(struct bench_ctx *ctx);
int bench_memory_randomized(struct bench_ctx *ctx);
int bench_memory_fragmented_heap(struct bench_ctx *ctx);
int bench_memory_malloc_query(struct bench_ctx *ctx);
int bench_memory_largest_after_fragmentation(struct bench_ctx *ctx);
int bench_memory_max_live_blocks(struct bench_ctx *ctx);
int bench_memory_mshrink(struct bench_ctx *ctx);

#endif
