#include "common.h"
#include "mm.h"
#include "sched.h"
#include "queue.h"
#include "loader.h"
#include "timer.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;

#define RUN_TEST(fn) do { \
	printf("[RUN ] %s\n", #fn); \
	fn(); \
	tests_passed++; \
	printf("[PASS] %s\n", #fn); \
} while (0)

static int count_fp_list(struct framephy_struct *fp) {
	int n = 0;
	while (fp != NULL) {
		n++;
		fp = fp->fp_next;
	}
	return n;
}

static int count_rg_list(struct vm_rg_struct *rg) {
	int n = 0;
	while (rg != NULL) {
		n++;
		rg = rg->rg_next;
	}
	return n;
}

static struct pcb_t *make_test_proc(uint32_t pid,
                                    uint32_t vmemsz,
                                    struct memphy_struct *mram,
                                    struct memphy_struct **mswp) {
	struct pcb_t *proc = (struct pcb_t *)calloc(1, sizeof(struct pcb_t));
	assert(proc != NULL);
	proc->pid = pid;
	proc->prio = 0;
	proc->priority = 0;
	proc->mm = (struct mm_struct *)calloc(1, sizeof(struct mm_struct));
	assert(proc->mm != NULL);
#ifdef MM_PAGING_HEAP_GODOWN
	proc->vmemsz = vmemsz;
#else
	(void)vmemsz;
#endif
	proc->mram = mram;
	proc->mswp = mswp;
	proc->active_mswp = mswp[0];
	assert(init_mm(proc->mm, proc) == 0);
	return proc;
}

static void destroy_test_proc(struct pcb_t *proc) {
	if (proc == NULL) return;
	if (proc->mm != NULL) {
		free_mm(proc->mm, proc);
	}
	if (proc->code != NULL) {
		free(proc->code->text);
		free(proc->code);
	}
	free(proc->page_table);
	free(proc);
}

/* 1. Verify PTE bitmasks (regression test for Frame 0 overwrite bug) */
static void test_pte_bitmasks(void) {
	uint32_t pte = 0;

	/* Frame 0 must be valid in init_pte and pte_set_fpn */
	assert(init_pte(&pte, 1, 0, 0, 0, 0, 0) == 0);
	assert(PAGING_PAGE_PRESENT(pte));
	assert(!PAGING_PAGE_SWAPPED(pte));
	assert(PAGING_FPN(pte) == 0);

	/* Test various FPN values up to 13-bit max (8191) */
	int test_fpns[] = {0, 1, 2, 7, 15, 255, 256, 1024, 4095, 8191};
	for (size_t i = 0; i < sizeof(test_fpns) / sizeof(test_fpns[0]); i++) {
		assert(pte_set_fpn(&pte, test_fpns[i]) == 0);
		assert(PAGING_PAGE_PRESENT(pte));
		assert(!PAGING_PAGE_SWAPPED(pte));
		assert((int)PAGING_FPN(pte) == test_fpns[i]);
	}

	/* Test swap type (bits 0..4) and swap offset (bits 5..25) */
	assert(pte_set_swap(&pte, 3, 1) == 0);
	assert(PAGING_PAGE_PRESENT(pte));
	assert(PAGING_PAGE_SWAPPED(pte));
	assert(PAGING_SWPTYP(pte) == 3);
	assert(PAGING_SWP(pte) == 1);

	assert(pte_set_swap(&pte, 2, 65535) == 0);
	assert(PAGING_SWPTYP(pte) == 2);
	assert(PAGING_SWP(pte) == 65535);

	/* Switching back to FPN must clear old swap bits cleanly */
	assert(pte_set_fpn(&pte, 5) == 0);
	assert(!PAGING_PAGE_SWAPPED(pte));
	assert(PAGING_FPN(pte) == 5);
}

/* 2. Verify MEMPHY random & sequential modes + bounds checking */
static void test_memphy_modes(void) {
	struct memphy_struct rdm, seq, empty_dev;
	assert(init_memphy(&rdm, 1024, 1) == 0);
	assert(init_memphy(&seq, 1024, 0) == 0);
	assert(init_memphy(&empty_dev, 0, 1) == 0);

	assert(count_fp_list(rdm.free_fp_list) == 4);
	assert(empty_dev.free_fp_list == NULL);
	assert(empty_dev.used_fp_list == NULL);

	BYTE val = 0;
	/* Random write/read */
	assert(MEMPHY_write(&rdm, 300, (BYTE)0xAB) == 0);
	assert(MEMPHY_read(&rdm, 300, &val) == 0);
	assert((unsigned char)val == 0xAB);

	/* Sequential write/read (previously broken due to inverted rdmflg check) */
	assert(MEMPHY_write(&seq, 512, (BYTE)0xCD) == 0);
	assert(MEMPHY_read(&seq, 512, &val) == 0);
	assert((unsigned char)val == 0xCD);

	/* Out-of-bounds must fail cleanly */
	assert(MEMPHY_read(&rdm, -1, &val) == -1);
	assert(MEMPHY_read(&rdm, 1024, &val) == -1);
	assert(MEMPHY_write(&seq, 2000, 1) == -1);

	free_memphy(&rdm);
	free_memphy(&seq);
	free_memphy(&empty_dev);
}

/* 3. Verify cross-process physical isolation & pgread register writeback */
static void test_process_isolation_and_read_write(void) {
	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
	struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];

	init_memphy(&mram, 4096, 1); /* 16 frames */
	init_memphy(&mswp[0], 4096, 1);
	for (int i = 1; i < PAGING_MAX_MMSWP; i++) init_memphy(&mswp[i], 0, 1);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) mswp_ptrs[i] = &mswp[i];

	struct pcb_t *p1 = make_test_proc(1, 0x10000, &mram, mswp_ptrs);
	struct pcb_t *p2 = make_test_proc(2, 0x10000, &mram, mswp_ptrs);

	assert(pgalloc(p1, 300, 0) == 0);
	assert(pgalloc(p2, 300, 0) == 0);

	/* Both write to virtual region 0, offset 20 with different bytes */
	assert(pgwrite(p1, (BYTE)0x42, 0, 20) == 0);
	assert(pgwrite(p2, (BYTE)0x99, 0, 20) == 0);

	/* Verify distinct physical frames (no Frame 0 aliasing!) */
	assert(PAGING_FPN(p1->mm->pgd[0]) != PAGING_FPN(p2->mm->pgd[0]));

	/* Verify pgread writes back into destination register accurately */
	assert(pgread(p1, 0, 20, 5) == 0);
	assert(p1->regs[5] == 0x42);

	assert(pgread(p2, 0, 20, 7) == 0);
	assert(p2->regs[7] == 0x99);

	/* Out-of-bounds and unallocated region access must fail */
	assert(pgwrite(p1, 1, 0, 300) == -1);
	assert(pgread(p1, 2, 0, 5) == -1);

	destroy_test_proc(p1);
	destroy_test_proc(p2);

	/* All 16 RAM frames must be fully reclaimed */
	assert(count_fp_list(mram.free_fp_list) == 16);
	assert(mram.used_fp_list == NULL);

	free_memphy(&mram);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) free_memphy(&mswp[i]);
}

/* 4. Verify Heap Go-Down strategy & Data/Heap collision prevention */
static void test_heap_godown_and_collision(void) {
	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
	struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];

	init_memphy(&mram, 8192, 1); /* 32 frames */
	init_memphy(&mswp[0], 8192, 1);
	for (int i = 1; i < PAGING_MAX_MMSWP; i++) init_memphy(&mswp[i], 0, 1);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) mswp_ptrs[i] = &mswp[i];

	/* Small 1024-byte (4-page) virtual address space to test exact collision */
	struct pcb_t *p = make_test_proc(1, 1024, &mram, mswp_ptrs);

	struct vm_area_struct *data_vma = get_vma_by_num(p->mm, VMA_DATA_ID);
	struct vm_area_struct *heap_vma = get_vma_by_num(p->mm, VMA_HEAP_ID);
	assert(data_vma != NULL && heap_vma != NULL);
	assert(data_vma->sbrk == 0);
	assert(heap_vma->sbrk == 1024);

	/* Data grows UP: [0, 512) */
	assert(pgalloc(p, 300, 0) == 0);
	assert(data_vma->sbrk == 512);
	assert(p->mm->symrgtbl[0].rg_start == 0);
	assert(p->mm->symrgtbl[0].rg_end == 300);

	/* Heap grows DOWN: [512, 1024) */
	assert(pgmalloc(p, 300, 1) == 0);
	assert(heap_vma->sbrk == 512);
	assert(p->mm->symrgtbl[1].rg_start == 724);
	assert(p->mm->symrgtbl[1].rg_end == 1024);
	assert(p->mm->symrgtbl[1].vmaid == VMA_HEAP_ID);

	/* Read/Write on Heap region */
	assert(pgwrite(p, (BYTE)0x7A, 1, 50) == 0);
	assert(pgread(p, 1, 50, 3) == 0);
	assert(p->regs[3] == 0x7A);

	/* Any further expansion of Data or Heap must fail due to collision! */
	assert(pgalloc(p, 256, 2) == -1);
	assert(pgmalloc(p, 256, 3) == -1);
	assert(data_vma->sbrk == 512);
	assert(heap_vma->sbrk == 512);

	/* Freeing Heap region returns space to Heap VMA, allowing reuse */
	assert(pgfree_data(p, 1) == 0);
	assert(pgmalloc(p, 500, 4) == 0); /* Fits in coalesced [512, 1024)! */
	assert(heap_vma->sbrk == 512);

	destroy_test_proc(p);
	assert(count_fp_list(mram.free_fp_list) == 32);
	assert(mram.used_fp_list == NULL);

	free_memphy(&mram);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) free_memphy(&mswp[i]);
}

/* 5. Verify Free-List Coalescing prevents external fragmentation */
static void test_freelist_coalescing(void) {
	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
	struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];

	init_memphy(&mram, 4096, 1);
	init_memphy(&mswp[0], 4096, 1);
	for (int i = 1; i < PAGING_MAX_MMSWP; i++) init_memphy(&mswp[i], 0, 1);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) mswp_ptrs[i] = &mswp[i];

	struct pcb_t *p = make_test_proc(1, 0x10000, &mram, mswp_ptrs);
	struct vm_area_struct *data_vma = get_vma_by_num(p->mm, VMA_DATA_ID);

	/* Allocate 3 regions inside initial 512B (2 pages) */
	assert(pgalloc(p, 100, 0) == 0); /* [0..100), leftover [100..256) */
	assert(pgalloc(p, 100, 1) == 0); /* [100..200), leftover [200..256) */
	assert(pgalloc(p, 100, 2) == 0); /* expands to 512B: [256..356), free [200..256), [356..512) */
	assert(data_vma->sbrk == 512);

	/* Free all 3 in out-of-order sequence: middle -> right -> left */
	assert(pgfree_data(p, 1) == 0);
	assert(pgfree_data(p, 2) == 0);
	assert(pgfree_data(p, 0) == 0);

	/* Must coalesce into ONE single region [0..512) */
	assert(count_rg_list(data_vma->vm_freerg_list) == 1);
	assert(data_vma->vm_freerg_list->rg_start == 0);
	assert(data_vma->vm_freerg_list->rg_end == 512);

	/* Re-allocating 500 bytes must succeed WITHOUT expanding sbrk */
	assert(pgalloc(p, 500, 3) == 0);
	assert(data_vma->sbrk == 512);

	/* Double-free must fail cleanly */
	assert(pgfree_data(p, 0) == -1);

	destroy_test_proc(p);
	assert(count_fp_list(mram.free_fp_list) == 16);

	free_memphy(&mram);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) free_memphy(&mswp[i]);
}

/* 6. Verify Page Swapping (Swap-Out + Swap-In) preserves exact byte values */
static void test_swapping_data_integrity(void) {
	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
	struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];

	/* Tiny RAM: only 2 frames (512B), SWAP: 16 frames (4096B) */
	init_memphy(&mram, 512, 1);
	init_memphy(&mswp[0], 4096, 1);
	for (int i = 1; i < PAGING_MAX_MMSWP; i++) init_memphy(&mswp[i], 0, 1);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) mswp_ptrs[i] = &mswp[i];

	struct pcb_t *p = make_test_proc(1, 0x10000, &mram, mswp_ptrs);

	/* Allocate 2 pages (512B) filling RAM completely */
	assert(pgalloc(p, 256, 0) == 0); /* Page 0 */
	assert(pgalloc(p, 256, 1) == 0); /* Page 1 */
	assert(pgwrite(p, (BYTE)0x11, 0, 10) == 0);
	assert(pgwrite(p, (BYTE)0x22, 1, 20) == 0);

	/* Allocate 3rd page -> forces FIFO eviction of Page 0 to SWAP! */
	assert(pgalloc(p, 256, 2) == 0); /* Page 2 */
	assert(PAGING_PAGE_SWAPPED(p->mm->pgd[0]));
	assert(pgwrite(p, (BYTE)0x33, 2, 30) == 0);

	/* Read back Page 0 -> triggers swap-in, must preserve 0x11! */
	assert(pgread(p, 0, 10, 5) == 0);
	assert(p->regs[5] == 0x11);

	/* Read back Page 1 & Page 2 -> all data intact! */
	assert(pgread(p, 1, 20, 6) == 0);
	assert(p->regs[6] == 0x22);
	assert(pgread(p, 2, 30, 7) == 0);
	assert(p->regs[7] == 0x33);

	destroy_test_proc(p);
	/* Both RAM (2 frames) and SWAP (16 frames) must be 100% reclaimed */
	assert(count_fp_list(mram.free_fp_list) == 2);
	assert(count_fp_list(mswp[0].free_fp_list) == 16);
	assert(mram.used_fp_list == NULL);

	free_memphy(&mram);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) free_memphy(&mswp[i]);
}

/* 7. Verify MLQ Scheduler priority ordering & slot replenishment */
static void test_mlq_scheduler(void) {
	init_scheduler();

	struct pcb_t p_high, p_low;
	memset(&p_high, 0, sizeof(p_high));
	memset(&p_low, 0, sizeof(p_low));
	p_high.pid = 1;
	p_high.prio = 138; /* slot = 140 - 138 = 2 */
	p_low.pid = 2;
	p_low.prio = 139;  /* slot = 140 - 139 = 1 */

	add_proc(&p_low);
	add_proc(&p_high);

	/* First 2 dispatches must pick p_high (2 slots) */
	struct pcb_t *g1 = get_proc();
	assert(g1 == &p_high);
	put_proc(g1);

	struct pcb_t *g2 = get_proc();
	assert(g2 == &p_high);
	put_proc(g2);

	/* 3rd dispatch: p_high exhausted its 2 slots, so p_low runs! */
	struct pcb_t *g3 = get_proc();
	assert(g3 == &p_low);
	put_proc(g3);

	/* 4th dispatch: both exhausted -> slots replenished -> p_high runs again! */
	struct pcb_t *g4 = get_proc();
	assert(g4 == &p_high);

	/* Drain remaining */
	assert(get_proc() == &p_low);
	assert(get_proc() == NULL);

	finish_scheduler();
}

/* 8. Verify loader parses MALLOC without falling through to FREE */
static void test_loader_malloc_parsing(void) {
	const char *tmp_path = "/tmp/simos_test_malloc_proc";
	FILE *f = fopen(tmp_path, "w");
	assert(f != NULL);
	fprintf(f, "5 6\n");
	fprintf(f, "calc\n");
	fprintf(f, "alloc 128 0\n");
	fprintf(f, "malloc 256 1\n");
	fprintf(f, "write 77 1 10\n");
	fprintf(f, "read 1 10 2\n");
	fprintf(f, "free 1\n");
	fclose(f);

	struct pcb_t *p = load(tmp_path);
	assert(p != NULL);
	assert(p->priority == 5);
	assert(p->code->size == 6);
	assert(p->code->text[0].opcode == CALC);
	assert(p->code->text[1].opcode == ALLOC);
	assert(p->code->text[1].arg_0 == 128 && p->code->text[1].arg_1 == 0);
	assert(p->code->text[2].opcode == MALLOC);
	assert(p->code->text[2].arg_0 == 256 && p->code->text[2].arg_1 == 1);
	assert(p->code->text[3].opcode == WRITE);
	assert(p->code->text[3].arg_0 == 77 && p->code->text[3].arg_1 == 1 && p->code->text[3].arg_2 == 10);
	assert(p->code->text[4].opcode == READ);
	assert(p->code->text[5].opcode == FREE && p->code->text[5].arg_0 == 1);

	destroy_test_proc(p);
	remove(tmp_path);
}

/* 9. Multi-threaded concurrency stress test (timer + scheduler + VM under TSan) */
struct worker_ctx {
	struct timer_id_t *tid;
	struct memphy_struct *mram;
	struct memphy_struct **mswp;
	uint32_t worker_id;
};

static void *concurrency_worker(void *arg) {
	struct worker_ctx *ctx = (struct worker_ctx *)arg;
	struct pcb_t *p = make_test_proc(100 + ctx->worker_id, 0x10000, ctx->mram, ctx->mswp);

	for (int tick = 0; tick < 15; tick++) {
		assert(pgalloc(p, 128, 0) == 0);
		assert(pgmalloc(p, 128, 1) == 0);
		BYTE marker = (BYTE)(0x30 + ctx->worker_id);
		assert(pgwrite(p, marker, 0, 10) == 0);
		assert(pgwrite(p, (BYTE)(marker + 1), 1, 10) == 0);
		assert(pgread(p, 0, 10, 4) == 0);
		assert(pgread(p, 1, 10, 5) == 0);
		assert(p->regs[4] == (uint32_t)(unsigned char)marker);
		assert(p->regs[5] == (uint32_t)(unsigned char)(marker + 1));
		assert(pgfree_data(p, 0) == 0);
		assert(pgfree_data(p, 1) == 0);

		next_slot(ctx->tid);
	}

	destroy_test_proc(p);
	detach_event(ctx->tid);
	return NULL;
}

struct sched_stress_ctx {
	int thread_id;
	int count;
	struct pcb_t *procs;
	int popped;
};

static void *sched_stress_worker(void *arg) {
	struct sched_stress_ctx *ctx = (struct sched_stress_ctx *)arg;
	for (int i = 0; i < ctx->count; i++) {
		add_proc(&ctx->procs[i]);
	}
	int local_popped = 0;
	for (int i = 0; i < ctx->count; i++) {
		struct pcb_t *p = NULL;
		while ((p = get_proc()) == NULL) {
			/* wait until another producer enqueues */
		}
		local_popped++;
	}
	ctx->popped = local_popped;
	return NULL;
}

static void test_multithreaded_stress(void) {
	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
	struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];

	init_memphy(&mram, 16384, 1); /* 64 frames */
	init_memphy(&mswp[0], 16384, 1);
	for (int i = 1; i < PAGING_MAX_MMSWP; i++) init_memphy(&mswp[i], 0, 1);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) mswp_ptrs[i] = &mswp[i];

	const int N = 4;
	pthread_t threads[4];
	struct worker_ctx ctxs[4];
	for (int i = 0; i < N; i++) {
		ctxs[i].tid = attach_event();
		ctxs[i].mram = &mram;
		ctxs[i].mswp = mswp_ptrs;
		ctxs[i].worker_id = (uint32_t)i;
	}

	start_timer();
	for (int i = 0; i < N; i++) {
		pthread_create(&threads[i], NULL, concurrency_worker, &ctxs[i]);
	}
	for (int i = 0; i < N; i++) {
		pthread_join(threads[i], NULL);
	}
	stop_timer();

	assert(count_fp_list(mram.free_fp_list) == 64);
	assert(mram.used_fp_list == NULL);

	free_memphy(&mram);
	for (int i = 0; i < PAGING_MAX_MMSWP; i++) free_memphy(&mswp[i]);

	/* Concurrent scheduler queue stress test */
	init_scheduler();
	struct pcb_t pool[4][12];
	struct sched_stress_ctx sctx[4];
	for (int t = 0; t < 4; t++) {
		for (int i = 0; i < 12; i++) {
			memset(&pool[t][i], 0, sizeof(struct pcb_t));
			pool[t][i].pid = (uint32_t)(t * 100 + i + 1);
			pool[t][i].prio = (uint32_t)((t + i) % 8);
		}
		sctx[t].thread_id = t;
		sctx[t].count = 12;
		sctx[t].procs = pool[t];
		sctx[t].popped = 0;
	}
	for (int t = 0; t < 4; t++) {
		pthread_create(&threads[t], NULL, sched_stress_worker, &sctx[t]);
	}
	int total_popped = 0;
	for (int t = 0; t < 4; t++) {
		pthread_join(threads[t], NULL);
		total_popped += sctx[t].popped;
	}
	assert(total_popped == 48);
	assert(get_proc() == NULL);
	finish_scheduler();
}

int main(void) {
	printf("=== Phase 1 Foundation & Correctness Test Suite ===\n");
	RUN_TEST(test_pte_bitmasks);
	RUN_TEST(test_memphy_modes);
	RUN_TEST(test_process_isolation_and_read_write);
	RUN_TEST(test_heap_godown_and_collision);
	RUN_TEST(test_freelist_coalescing);
	RUN_TEST(test_swapping_data_integrity);
	RUN_TEST(test_mlq_scheduler);
	RUN_TEST(test_loader_malloc_parsing);
	RUN_TEST(test_multithreaded_stress);
	printf("=== ALL %d TESTS PASSED ===\n", tests_passed);
	return 0;
}
