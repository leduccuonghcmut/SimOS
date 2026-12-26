/*
 * PAGING based Memory Management
 * Virtual memory module mm/mm-vm.c
 */

#include "mm.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>

#ifdef MM_PAGING

static pthread_mutex_t mem_lock = PTHREAD_MUTEX_INITIALIZER;

static int is_heap_godown(int vmaid)
{
#ifdef MM_PAGING_HEAP_GODOWN
	return (vmaid == VMA_HEAP_ID);
#else
	(void)vmaid;
	return 0;
#endif
}

/*
 * get_vma_by_num - get vm area by vmaid
 */
struct vm_area_struct *get_vma_by_num(struct mm_struct *mm, int vmaid)
{
	if (mm == NULL || mm->mmap == NULL) {
		return NULL;
	}

	struct vm_area_struct *pvma = mm->mmap;
	while (pvma != NULL) {
		if (pvma->vm_id == (unsigned long)vmaid) {
			return pvma;
		}
		pvma = pvma->vm_next;
	}
	return NULL;
}

/*
 * get_symrg_byid - get mem region by region ID
 */
struct vm_rg_struct *get_symrg_byid(struct mm_struct *mm, int rgid)
{
	if (mm == NULL || rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ) {
		return NULL;
	}
	return &mm->symrgtbl[rgid];
}

/*
 * enlist_vm_freerg_list - insert a freed region into vmaid's free list
 * in ascending address order and coalesce adjacent regions.
 *
 * Ownership: on success (return 0), rg_elmt is owned (or merged and freed)
 * by the free list. On failure (return -1), caller retains ownership.
 */
int enlist_vm_freerg_list(struct mm_struct *mm, int vmaid, struct vm_rg_struct *rg_elmt)
{
	if (mm == NULL || rg_elmt == NULL) {
		return -1;
	}
	if (rg_elmt->rg_start >= rg_elmt->rg_end) {
		return -1;
	}

	struct vm_area_struct *cur_vma = get_vma_by_num(mm, vmaid);
	if (cur_vma == NULL) {
		return -1;
	}

	rg_elmt->vmaid = vmaid;
	rg_elmt->rg_next = NULL;

	/* Insert in ascending order of rg_start */
	struct vm_rg_struct *prev = NULL;
	struct vm_rg_struct *curr = cur_vma->vm_freerg_list;
	while (curr != NULL && curr->rg_start < rg_elmt->rg_start) {
		prev = curr;
		curr = curr->rg_next;
	}

	/* Link rg_elmt between prev and curr */
	rg_elmt->rg_next = curr;
	if (prev == NULL) {
		cur_vma->vm_freerg_list = rg_elmt;
	} else {
		prev->rg_next = rg_elmt;
	}

	/* Coalesce with predecessor if contiguous */
	struct vm_rg_struct *merged = rg_elmt;
	if (prev != NULL && prev->rg_end == rg_elmt->rg_start) {
		prev->rg_end = rg_elmt->rg_end;
		prev->rg_next = rg_elmt->rg_next;
		free(rg_elmt);
		merged = prev;
	}

	/* Coalesce with successor if contiguous */
	struct vm_rg_struct *next = merged->rg_next;
	if (next != NULL && merged->rg_end == next->rg_start) {
		merged->rg_end = next->rg_end;
		merged->rg_next = next->rg_next;
		free(next);
	}

	return 0;
}

/*
 * validate_overlap_vm_area - ensure [vmastart, vmaend) does not overlap
 * any other VMA in caller->mm->mmap (overflow-safe comparison).
 */
int validate_overlap_vm_area(struct pcb_t *caller, int vmaid,
                             unsigned long vmastart, unsigned long vmaend)
{
	if (caller == NULL || caller->mm == NULL) {
		return -1;
	}

	unsigned long a_lo = (vmastart <= vmaend) ? vmastart : vmaend;
	unsigned long a_hi = (vmastart <= vmaend) ? vmaend : vmastart;
	if (a_lo == a_hi) {
		return 0;
	}

	struct vm_area_struct *vma = caller->mm->mmap;
	while (vma != NULL) {
		if (vma->vm_id != (unsigned long)vmaid) {
			unsigned long b_lo = (vma->vm_start <= vma->vm_end)
				? vma->vm_start : vma->vm_end;
			unsigned long b_hi = (vma->vm_start <= vma->vm_end)
				? vma->vm_end : vma->vm_start;
			if (b_lo < b_hi && OVERLAP(a_lo, a_hi, b_lo, b_hi)) {
				return -1;
			}
		}
		vma = vma->vm_next;
	}
	return 0;
}

/*
 * inc_vma_limit - expand a VMA (grow-up for Data, grow-down for Heap when
 * MM_PAGING_HEAP_GODOWN is enabled) and map physical frames.
 * Only updates sbrk/vm_end after vm_map_ram() succeeds.
 */
int inc_vma_limit(struct pcb_t *caller, int vmaid, int inc_sz)
{
	if (caller == NULL || caller->mm == NULL || inc_sz <= 0) {
		return -1;
	}

	struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
	if (cur_vma == NULL) {
		return -1;
	}

	unsigned long inc_amt = PAGING_PAGE_ALIGNSZ((unsigned long)inc_sz);
	int incnumpage = (int)(inc_amt / PAGING_PAGESZ);
	struct vm_rg_struct newrg;
	memset(&newrg, 0, sizeof(newrg));

	if (is_heap_godown(vmaid)) {
		if (cur_vma->sbrk < inc_amt) {
			return -1; /* Underflow below address 0 */
		}
		unsigned long new_sbrk = cur_vma->sbrk - inc_amt;
		unsigned long old_sbrk = cur_vma->sbrk;

		if (validate_overlap_vm_area(caller, vmaid, new_sbrk, old_sbrk) < 0) {
			return -1; /* Collides with Data segment */
		}

		if (vm_map_ram(caller, new_sbrk, old_sbrk, new_sbrk, incnumpage, &newrg) < 0) {
			return -1;
		}

		cur_vma->sbrk = new_sbrk;
		cur_vma->vm_end = new_sbrk;
	} else {
		unsigned long max_bus = (unsigned long)BIT(PAGING_CPU_BUS_WIDTH);
		unsigned long old_sbrk = cur_vma->sbrk;
		if (inc_amt > max_bus - old_sbrk) {
			return -1; /* Exceeds CPU address bus */
		}
		unsigned long new_sbrk = old_sbrk + inc_amt;

		if (validate_overlap_vm_area(caller, vmaid, old_sbrk, new_sbrk) < 0) {
			return -1; /* Collides with Heap segment */
		}

		if (vm_map_ram(caller, old_sbrk, new_sbrk, old_sbrk, incnumpage, &newrg) < 0) {
			return -1;
		}

		cur_vma->sbrk = new_sbrk;
		cur_vma->vm_end = new_sbrk;
	}

	return 0;
}

/*
 * get_free_vmrg_area - find a First-Fit free region of at least `size` bytes
 */
int get_free_vmrg_area(struct pcb_t *caller, int vmaid, int size, struct vm_rg_struct *newrg)
{
	if (caller == NULL || caller->mm == NULL || newrg == NULL || size <= 0) {
		return -1;
	}

	struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
	if (cur_vma == NULL || cur_vma->vm_freerg_list == NULL) {
		return -1;
	}

	struct vm_rg_struct *prev = NULL;
	struct vm_rg_struct *rgit = cur_vma->vm_freerg_list;
	unsigned long req_sz = (unsigned long)size;

	while (rgit != NULL) {
		if (rgit->rg_end >= rgit->rg_start &&
		    (rgit->rg_end - rgit->rg_start) >= req_sz) {
			newrg->rg_start = rgit->rg_start;
			newrg->rg_end = rgit->rg_start + req_sz;
			newrg->vmaid = vmaid;
			newrg->rg_next = NULL;

			if (rgit->rg_start + req_sz < rgit->rg_end) {
				rgit->rg_start += req_sz;
			} else {
				/* Consumed entire node: unlink and free */
				if (prev == NULL) {
					cur_vma->vm_freerg_list = rgit->rg_next;
				} else {
					prev->rg_next = rgit->rg_next;
				}
				free(rgit);
			}
			return 0;
		}
		prev = rgit;
		rgit = rgit->rg_next;
	}

	return -1;
}

/*
 * __alloc - allocate a memory region in VMA `vmaid` (0=Data, 1=Heap)
 */
int __alloc(struct pcb_t *caller, int vmaid, int rgid, int size, int *alloc_addr)
{
	if (caller == NULL || caller->mm == NULL || alloc_addr == NULL ||
	    rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ || size <= 0) {
		return -1;
	}

#ifdef SYNC
	pthread_mutex_lock(&mem_lock);
#endif

	struct vm_rg_struct rgnode;
	if (get_free_vmrg_area(caller, vmaid, size, &rgnode) == 0) {
		caller->mm->symrgtbl[rgid].rg_start = rgnode.rg_start;
		caller->mm->symrgtbl[rgid].rg_end = rgnode.rg_end;
		caller->mm->symrgtbl[rgid].vmaid = vmaid;
		*alloc_addr = (int)rgnode.rg_start;
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return 0;
	}

	struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
	if (cur_vma == NULL) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1;
	}

	unsigned long old_sbrk = cur_vma->sbrk;
	if (inc_vma_limit(caller, vmaid, size) < 0) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1;
	}

	unsigned long req_sz = (unsigned long)size;
	unsigned long reg_start = 0;
	unsigned long reg_end = 0;
	unsigned long rem_start = 0;
	unsigned long rem_end = 0;

	if (is_heap_godown(vmaid)) {
		/* Allocate top portion of newly expanded downward block */
		reg_start = old_sbrk - req_sz;
		reg_end = old_sbrk;
		/* Leftover sits below reg_start down to new sbrk */
		rem_start = cur_vma->sbrk;
		rem_end = reg_start;
	} else {
		/* Allocate bottom portion of newly expanded upward block */
		reg_start = old_sbrk;
		reg_end = old_sbrk + req_sz;
		/* Leftover sits above reg_end up to new sbrk */
		rem_start = reg_end;
		rem_end = cur_vma->sbrk;
	}

	caller->mm->symrgtbl[rgid].rg_start = reg_start;
	caller->mm->symrgtbl[rgid].rg_end = reg_end;
	caller->mm->symrgtbl[rgid].vmaid = vmaid;
	*alloc_addr = (int)reg_start;

	if (rem_start < rem_end) {
		struct vm_rg_struct *rem = init_vm_rg(rem_start, rem_end);
		if (rem != NULL) {
			if (enlist_vm_freerg_list(caller->mm, vmaid, rem) < 0) {
				free(rem);
			}
		}
	}

#ifdef SYNC
	pthread_mutex_unlock(&mem_lock);
#endif
	return 0;
}

/*
 * __free - free a region and coalesce into its owning VMA's free list
 */
int __free(struct pcb_t *caller, int vmaid, int rgid)
{
	if (caller == NULL || caller->mm == NULL ||
	    rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ) {
		return -1;
	}

#ifdef SYNC
	pthread_mutex_lock(&mem_lock);
#endif

	struct vm_rg_struct *sym = &caller->mm->symrgtbl[rgid];
	if (sym->rg_start >= sym->rg_end) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1; /* Region not currently allocated */
	}

	int target_vmaid = (vmaid >= 0) ? vmaid : sym->vmaid;
	struct vm_rg_struct *rgnode = init_vm_rg(sym->rg_start, sym->rg_end);
	if (rgnode == NULL) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1;
	}

	sym->rg_start = 0;
	sym->rg_end = 0;
	sym->vmaid = 0;

	if (enlist_vm_freerg_list(caller->mm, target_vmaid, rgnode) < 0) {
		free(rgnode);
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1;
	}

#ifdef SYNC
	pthread_mutex_unlock(&mem_lock);
#endif
	return 0;
}

/*
 * pgalloc - allocate in Data segment (vmaid = 0)
 */
int pgalloc(struct pcb_t *proc, uint32_t size, uint32_t reg_index)
{
	int addr = 0;
	int ret = __alloc(proc, VMA_DATA_ID, (int)reg_index, (int)size, &addr);
	if (ret == 0 && reg_index < NUM_REGS) {
		proc->regs[reg_index] = (addr_t)addr;
	}
	return ret;
}

/*
 * pgmalloc - allocate in Heap segment (vmaid = 1)
 */
int pgmalloc(struct pcb_t *proc, uint32_t size, uint32_t reg_index)
{
	int addr = 0;
	int ret = __alloc(proc, VMA_HEAP_ID, (int)reg_index, (int)size, &addr);
	if (ret == 0 && reg_index < NUM_REGS) {
		proc->regs[reg_index] = (addr_t)addr;
	}
	return ret;
}

/*
 * pgfree_data - free a region from whichever VMA (Data or Heap) owns it
 */
int pgfree_data(struct pcb_t *proc, uint32_t reg_index)
{
	return __free(proc, -1, (int)reg_index);
}

/* Helper: locate a free swap frame across active_mswp or any configured mswp[] */
static int find_free_swap(struct pcb_t *caller, int *out_swptyp, int *out_swpfpn)
{
	int swpfpn = -1;
	if (caller->active_mswp != NULL &&
	    MEMPHY_get_freefp(caller->active_mswp, &swpfpn) == 0) {
		int swptyp = 0;
		if (caller->mswp != NULL) {
			for (int i = 0; i < PAGING_MAX_MMSWP; i++) {
				if (caller->mswp[i] == caller->active_mswp) {
					swptyp = i;
					break;
				}
			}
		}
		*out_swptyp = swptyp;
		*out_swpfpn = swpfpn;
		return 0;
	}

	if (caller->mswp != NULL) {
		for (int i = 0; i < PAGING_MAX_MMSWP; i++) {
			if (caller->mswp[i] != NULL && caller->mswp[i]->maxsz > 0 &&
			    MEMPHY_get_freefp(caller->mswp[i], &swpfpn) == 0) {
				*out_swptyp = i;
				*out_swpfpn = swpfpn;
				return 0;
			}
		}
	}
	return -1;
}

/*
 * pg_getpage - ensure virtual page `pgn` is resident in RAM (swap-in if needed).
 * Caller must hold mem_lock.
 */
int pg_getpage(struct mm_struct *mm, int pgn, int *fpn, struct pcb_t *caller)
{
	if (mm == NULL || fpn == NULL || caller == NULL ||
	    pgn < 0 || pgn >= (int)PAGING_MAX_PGN) {
		return -1;
	}

	uint32_t pte = mm->pgd[pgn];
	if (!PAGING_PAGE_PRESENT(pte)) {
		/* Accessing an unmapped virtual page */
		return -1;
	}

	if (PAGING_PAGE_SWAPPED(pte)) {
		int tgt_swptyp = (int)PAGING_SWPTYP(pte);
		int tgt_swpfpn = (int)PAGING_SWP(pte);
		struct memphy_struct *src_swp =
			(caller->mswp != NULL && tgt_swptyp >= 0 &&
			 tgt_swptyp < PAGING_MAX_MMSWP && caller->mswp[tgt_swptyp] != NULL)
			? caller->mswp[tgt_swptyp]
			: caller->active_mswp;

		if (src_swp == NULL) {
			return -1;
		}

		int ram_fpn = -1;
		if (MEMPHY_get_freefp(caller->mram, &ram_fpn) == 0) {
			/* RAM has free space: swap directly in without evicting */
			__swap_cp_page(src_swp, tgt_swpfpn, caller->mram, ram_fpn);
			MEMPHY_put_freefp(src_swp, tgt_swpfpn);
			MEMPHY_put_usedfp(caller->mram, ram_fpn, mm);
			pte_set_fpn(&mm->pgd[pgn], ram_fpn);
			enlist_pgn_node(&mm->fifo_pgn, pgn);
		} else {
			/* RAM full: evict a local victim page to SWAP */
			int vicpgn = -1;
			if (find_victim_page(mm, &vicpgn) < 0) {
				return -1;
			}
			int vicfpn = (int)PAGING_FPN(mm->pgd[vicpgn]);

			int dst_swptyp = -1, dst_swpfpn = -1;
			if (find_free_swap(caller, &dst_swptyp, &dst_swpfpn) < 0) {
				enlist_pgn_node(&mm->fifo_pgn, vicpgn);
				return -1;
			}
			struct memphy_struct *dst_swp =
				(caller->mswp != NULL && caller->mswp[dst_swptyp] != NULL)
				? caller->mswp[dst_swptyp]
				: caller->active_mswp;

			__swap_cp_page(caller->mram, vicfpn, dst_swp, dst_swpfpn);
			__swap_cp_page(src_swp, tgt_swpfpn, caller->mram, vicfpn);
			MEMPHY_put_freefp(src_swp, tgt_swpfpn);

			pte_set_swap(&mm->pgd[vicpgn], dst_swptyp, dst_swpfpn);
			pte_set_fpn(&mm->pgd[pgn], vicfpn);
			enlist_pgn_node(&mm->fifo_pgn, pgn);
		}
	}

	*fpn = (int)PAGING_FPN(mm->pgd[pgn]);
	return 0;
}

/*
 * pg_getval - read byte at virtual address `addr` (caller must hold mem_lock)
 */
int pg_getval(struct mm_struct *mm, unsigned long addr, BYTE *data, struct pcb_t *caller)
{
	int pgn = (int)PAGING_PGN(addr);
	int off = (int)PAGING_OFFST(addr);
	int fpn = -1;

	if (pg_getpage(mm, pgn, &fpn, caller) != 0) {
		return -1;
	}

	int phyaddr = (fpn << PAGING_ADDR_FPN_LOBIT) + off;
	return MEMPHY_read(caller->mram, phyaddr, data);
}

/*
 * pg_setval - write byte at virtual address `addr` (caller must hold mem_lock)
 */
int pg_setval(struct mm_struct *mm, unsigned long addr, BYTE value, struct pcb_t *caller)
{
	int pgn = (int)PAGING_PGN(addr);
	int off = (int)PAGING_OFFST(addr);
	int fpn = -1;

	if (pg_getpage(mm, pgn, &fpn, caller) != 0) {
		return -1;
	}

	int phyaddr = (fpn << PAGING_ADDR_FPN_LOBIT) + off;
	if (MEMPHY_write(caller->mram, phyaddr, value) != 0) {
		return -1;
	}

	SETBIT(mm->pgd[pgn], PAGING_PTE_DIRTY_MASK);
	return 0;
}

/*
 * __read - read a byte from allocated region `rgid` at `offset`
 */
int __read(struct pcb_t *caller, int vmaid, int rgid, int offset, BYTE *data)
{
	if (caller == NULL || caller->mm == NULL || data == NULL || offset < 0) {
		return -1;
	}

#ifdef SYNC
	pthread_mutex_lock(&mem_lock);
#endif

	struct vm_rg_struct *currg = get_symrg_byid(caller->mm, rgid);
	if (currg == NULL || currg->rg_start >= currg->rg_end ||
	    (unsigned long)offset >= (currg->rg_end - currg->rg_start)) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1; /* Invalid or out-of-bounds memory access */
	}

	int target_vmaid = (vmaid >= 0) ? vmaid : currg->vmaid;
	struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, target_vmaid);
	if (cur_vma == NULL) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1;
	}

	int ret = pg_getval(caller->mm, currg->rg_start + (unsigned long)offset, data, caller);

#ifdef SYNC
	pthread_mutex_unlock(&mem_lock);
#endif
	return ret;
}

/*
 * pgread - PAGING-based read instruction
 */
int pgread(struct pcb_t *proc, uint32_t source, uint32_t offset, uint32_t destination)
{
	BYTE data = 0;
	int val = __read(proc, -1, (int)source, (int)offset, &data);
	if (val == 0 && destination < NUM_REGS) {
		proc->regs[destination] = (uint32_t)(unsigned char)data;
	}

#ifdef IODUMP
	if (val == 0) {
#ifdef SYNC
		pthread_mutex_lock(&mem_lock);
#endif
		printf("read region=%u offset=%u value=%u\n",
		       source, offset, (unsigned int)(unsigned char)data);
#ifdef PAGETBL_DUMP
		print_pgtbl(proc, 0, (uint32_t)-1);
#endif
		MEMPHY_dump(proc->mram);
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
	}
#endif

	return val;
}

/*
 * __write - write a byte to allocated region `rgid` at `offset`
 */
int __write(struct pcb_t *caller, int vmaid, int rgid, int offset, BYTE value)
{
	if (caller == NULL || caller->mm == NULL || offset < 0) {
		return -1;
	}

#ifdef SYNC
	pthread_mutex_lock(&mem_lock);
#endif

	struct vm_rg_struct *currg = get_symrg_byid(caller->mm, rgid);
	if (currg == NULL || currg->rg_start >= currg->rg_end ||
	    (unsigned long)offset >= (currg->rg_end - currg->rg_start)) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1; /* Invalid or out-of-bounds memory access */
	}

	int target_vmaid = (vmaid >= 0) ? vmaid : currg->vmaid;
	struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, target_vmaid);
	if (cur_vma == NULL) {
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
		return -1;
	}

	int ret = pg_setval(caller->mm, currg->rg_start + (unsigned long)offset, value, caller);

#ifdef SYNC
	pthread_mutex_unlock(&mem_lock);
#endif
	return ret;
}

/*
 * pgwrite - PAGING-based write instruction (dumps AFTER write completes)
 */
int pgwrite(struct pcb_t *proc, BYTE data, uint32_t destination, uint32_t offset)
{
	int val = __write(proc, -1, (int)destination, (int)offset, data);

#ifdef IODUMP
	if (val == 0) {
#ifdef SYNC
		pthread_mutex_lock(&mem_lock);
#endif
		printf("write region=%u offset=%u value=%u\n",
		       destination, offset, (unsigned int)(unsigned char)data);
#ifdef PAGETBL_DUMP
		print_pgtbl(proc, 0, (uint32_t)-1);
#endif
		MEMPHY_dump(proc->mram);
#ifdef SYNC
		pthread_mutex_unlock(&mem_lock);
#endif
	}
#endif

	return val;
}

/*
 * free_pcb_memph - reclaim all RAM and SWAP frames owned by a process
 */
int free_pcb_memph(struct pcb_t *caller)
{
	if (caller == NULL || caller->mm == NULL || caller->mm->pgd == NULL) {
		return -1;
	}

#ifdef SYNC
	pthread_mutex_lock(&mem_lock);
#endif

	for (uint32_t pagenum = 0; pagenum < PAGING_MAX_PGN; pagenum++) {
		uint32_t pte = caller->mm->pgd[pagenum];
		if (!PAGING_PAGE_PRESENT(pte)) {
			continue;
		}

		if (PAGING_PAGE_SWAPPED(pte)) {
			int swptyp = (int)PAGING_SWPTYP(pte);
			int swpfpn = (int)PAGING_SWP(pte);
			struct memphy_struct *swp =
				(caller->mswp != NULL && swptyp >= 0 &&
				 swptyp < PAGING_MAX_MMSWP && caller->mswp[swptyp] != NULL)
				? caller->mswp[swptyp]
				: caller->active_mswp;
			if (swp != NULL) {
				MEMPHY_put_freefp(swp, swpfpn);
			}
		} else {
			int fpn = (int)PAGING_FPN(pte);
			if (caller->mram != NULL) {
				MEMPHY_remove_usedfp(caller->mram, fpn);
				MEMPHY_put_freefp(caller->mram, fpn);
			}
		}
		caller->mm->pgd[pagenum] = 0;
	}

#ifdef SYNC
	pthread_mutex_unlock(&mem_lock);
#endif
	return 0;
}

/*
 * find_victim_page - pop oldest resident page (FIFO tail) from mm->fifo_pgn
 */
int find_victim_page(struct mm_struct *mm, int *retpgn)
{
	if (mm == NULL || retpgn == NULL || mm->fifo_pgn == NULL) {
		return -1;
	}

	struct pgn_t *pg = mm->fifo_pgn;
	if (pg->pg_next == NULL) {
		*retpgn = pg->pgn;
		free(pg);
		mm->fifo_pgn = NULL;
		return 0;
	}

	while (pg->pg_next->pg_next != NULL) {
		pg = pg->pg_next;
	}
	*retpgn = pg->pg_next->pgn;
	free(pg->pg_next);
	pg->pg_next = NULL;
	return 0;
}

#endif /* MM_PAGING */
