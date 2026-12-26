/*
 * PAGING based Memory Management
 * Memory management unit mm/mm.c
 */

#include "mm.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/*
 * init_pte - Initialize PTE entry
 */
int init_pte(uint32_t *pte,
             int pre,    /* present */
             int fpn,    /* FPN */
             int drt,    /* dirty */
             int swp,    /* swap */
             int swptyp, /* swap type */
             int swpoff) /* swap offset */
{
	if (pte == NULL) {
		return -1;
	}
	*pte = 0;
	if (pre != 0) {
		if (swp == 0) { /* Online page in RAM */
			if (fpn < 0) {
				return -1;
			}
			SETBIT(*pte, PAGING_PTE_PRESENT_MASK);
			CLRBIT(*pte, PAGING_PTE_SWAPPED_MASK);
			if (drt) {
				SETBIT(*pte, PAGING_PTE_DIRTY_MASK);
			}
			SETVAL(*pte, fpn, PAGING_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);
		} else { /* Swapped page in SWAP */
			if (swptyp < 0 || swpoff < 0) {
				return -1;
			}
			SETBIT(*pte, PAGING_PTE_PRESENT_MASK);
			SETBIT(*pte, PAGING_PTE_SWAPPED_MASK);
			CLRBIT(*pte, PAGING_PTE_DIRTY_MASK);
			SETVAL(*pte, swptyp, PAGING_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT);
			SETVAL(*pte, swpoff, PAGING_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT);
		}
	}
	return 0;
}

/*
 * pte_set_swap - Set PTE entry for swapped page
 */
int pte_set_swap(uint32_t *pte, int swptyp, int swpoff)
{
	if (pte == NULL || swptyp < 0 || swpoff < 0) {
		return -1;
	}
	*pte = 0;
	SETBIT(*pte, PAGING_PTE_PRESENT_MASK);
	SETBIT(*pte, PAGING_PTE_SWAPPED_MASK);
	SETVAL(*pte, swptyp, PAGING_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT);
	SETVAL(*pte, swpoff, PAGING_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT);
	return 0;
}

/*
 * pte_set_fpn - Set PTE entry for online page in RAM
 */
int pte_set_fpn(uint32_t *pte, int fpn)
{
	if (pte == NULL || fpn < 0) {
		return -1;
	}
	*pte = 0;
	SETBIT(*pte, PAGING_PTE_PRESENT_MASK);
	CLRBIT(*pte, PAGING_PTE_SWAPPED_MASK);
	SETVAL(*pte, fpn, PAGING_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);
	return 0;
}

/*
 * vmap_page_range - map a range of pages at page-aligned address
 */
int vmap_page_range(struct pcb_t *caller,
                    unsigned long addr,
                    int pgnum,
                    struct framephy_struct *frames,
                    struct vm_rg_struct *ret_rg)
{
	if (caller == NULL || caller->mm == NULL || ret_rg == NULL) {
		return -1;
	}

	struct framephy_struct *fpit = frames;
	int pgit = 0;

	ret_rg->rg_start = addr;
	ret_rg->rg_end = addr;

	for (pgit = 0; pgit < pgnum && fpit != NULL; pgit++) {
		unsigned long pgn = PAGING_PGN(addr + (unsigned long)pgit * PAGING_PAGESZ);
		if (pgn >= PAGING_MAX_PGN) {
			return -1;
		}
		pte_set_fpn(&caller->mm->pgd[pgn], fpit->fpn);
		enlist_pgn_node(&caller->mm->fifo_pgn, (int)pgn);
		fpit = fpit->fp_next;
	}

	ret_rg->rg_end = addr + (unsigned long)pgit * PAGING_PAGESZ;
	return (pgit == pgnum) ? 0 : -1;
}

static void free_frame_list(struct framephy_struct *lst)
{
	while (lst != NULL) {
		struct framephy_struct *next = lst->fp_next;
		free(lst);
		lst = next;
	}
}

/* Helper: allocate a free swap frame across active_mswp or any mswp[] device */
static int alloc_swap_frame(struct pcb_t *caller, int *out_swptyp, int *out_swpfpn)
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
 * alloc_pages_range - allocate req_pgnum frames in RAM (swapping out if needed)
 */
int alloc_pages_range(struct pcb_t *caller, int req_pgnum, struct framephy_struct **frm_lst)
{
	if (caller == NULL || frm_lst == NULL || req_pgnum < 0) {
		return -1;
	}
	*frm_lst = NULL;

	/* Track fresh frames separately from evicted frames for clean rollback on OOM */
	struct framephy_struct *fresh_frames = NULL;

	for (int pgit = 0; pgit < req_pgnum; pgit++) {
		int fpn = -1;
		if (MEMPHY_get_freefp(caller->mram, &fpn) == 0) {
			struct framephy_struct *newfp =
				(struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
			if (newfp == NULL) {
				MEMPHY_put_freefp(caller->mram, fpn);
				goto rollback;
			}
			newfp->fpn = fpn;
			newfp->owner = caller->mm;
			newfp->fp_next = *frm_lst;
			*frm_lst = newfp;

			/* Dedicated node for used_fp_list (never shared with *frm_lst!) */
			MEMPHY_put_usedfp(caller->mram, fpn, caller->mm);

			/* Record fresh frame for potential rollback */
			struct framephy_struct *rec =
				(struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
			if (rec != NULL) {
				rec->fpn = fpn;
				rec->fp_next = fresh_frames;
				fresh_frames = rec;
			}
		} else {
			/* RAM full: evict a local victim page to SWAP */
			int victim_pgn = -1;
			if (find_victim_page(caller->mm, &victim_pgn) < 0) {
#ifdef MMDBG
				printf("OOM: couldn't find local victim page for PID %u\n", caller->pid);
#endif
				goto rollback;
			}

			uint32_t victim_pte = caller->mm->pgd[victim_pgn];
			int victim_fpn = (int)PAGING_FPN(victim_pte);
			int swptyp = -1, swpfpn = -1;
			if (alloc_swap_frame(caller, &swptyp, &swpfpn) < 0) {
				/* Re-enqueue victim_pgn since we could not swap it out */
				enlist_pgn_node(&caller->mm->fifo_pgn, victim_pgn);
				for (struct framephy_struct *it = fresh_frames; it != NULL; it = it->fp_next) {
					MEMPHY_remove_usedfp(caller->mram, it->fpn);
					MEMPHY_put_freefp(caller->mram, it->fpn);
				}
				free_frame_list(fresh_frames);
				free_frame_list(*frm_lst);
				*frm_lst = NULL;
				return -3000;
			}

			struct memphy_struct *dst_swp =
				(caller->mswp != NULL && caller->mswp[swptyp] != NULL)
				? caller->mswp[swptyp]
				: caller->active_mswp;

			__swap_cp_page(caller->mram, victim_fpn, dst_swp, swpfpn);
			pte_set_swap(&caller->mm->pgd[victim_pgn], swptyp, swpfpn);

			struct framephy_struct *newfp =
				(struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
			if (newfp == NULL) {
				goto rollback;
			}
			newfp->fpn = victim_fpn;
			newfp->owner = caller->mm;
			newfp->fp_next = *frm_lst;
			*frm_lst = newfp;
		}
	}

	free_frame_list(fresh_frames);
	return 0;

rollback:
	/* Release any newly acquired free RAM frames back to mram */
	for (struct framephy_struct *it = fresh_frames; it != NULL; it = it->fp_next) {
		MEMPHY_remove_usedfp(caller->mram, it->fpn);
		MEMPHY_put_freefp(caller->mram, it->fpn);
	}
	free_frame_list(fresh_frames);
	free_frame_list(*frm_lst);
	*frm_lst = NULL;
	return -1;
}

/*
 * vm_map_ram - allocate frames and map virtual page range into RAM
 */
int vm_map_ram(struct pcb_t *caller,
               unsigned long astart,
               unsigned long aend,
               unsigned long mapstart,
               int incpgnum,
               struct vm_rg_struct *ret_rg)
{
	(void)astart;
	(void)aend;

	struct framephy_struct *frm_lst = NULL;
	int ret_alloc = alloc_pages_range(caller, incpgnum, &frm_lst);

	if (ret_alloc == -3000) {
#ifdef MMDBG
		printf("OOM: vm_map_ram out of swap memory\n");
#endif
		return -1;
	}
	if (ret_alloc < 0) {
		return -1;
	}

	int ret_map = vmap_page_range(caller, mapstart, incpgnum, frm_lst, ret_rg);
	free_frame_list(frm_lst);
	return ret_map;
}

/*
 * __swap_cp_page - copy page bytes between physical devices (RAM <-> SWAP)
 */
int __swap_cp_page(struct memphy_struct *mpsrc, int srcfpn,
                   struct memphy_struct *mpdst, int dstfpn)
{
	if (mpsrc == NULL || mpdst == NULL || srcfpn < 0 || dstfpn < 0) {
		return -1;
	}

	for (int cellidx = 0; cellidx < PAGING_PAGESZ; cellidx++) {
		int addrsrc = srcfpn * PAGING_PAGESZ + cellidx;
		int addrdst = dstfpn * PAGING_PAGESZ + cellidx;

		BYTE data = 0;
		if (MEMPHY_read(mpsrc, addrsrc, &data) != 0) {
			return -1;
		}
		if (MEMPHY_write(mpdst, addrdst, data) != 0) {
			return -1;
		}
	}
	return 0;
}

/*
 * init_mm - Initialize Memory Management instance with Data (vmaid=0) and Heap (vmaid=1)
 */
int init_mm(struct mm_struct *mm, struct pcb_t *caller)
{
	if (mm == NULL) {
		return -1;
	}

	mm->pgd = (uint32_t *)calloc(PAGING_MAX_PGN, sizeof(uint32_t));
	if (mm->pgd == NULL) {
		return -1;
	}
	memset(mm->symrgtbl, 0, sizeof(mm->symrgtbl));
	mm->fifo_pgn = NULL;

	/* VMA 0: Data segment (grows UP from 0) */
	struct vm_area_struct *vma0 =
		(struct vm_area_struct *)calloc(1, sizeof(struct vm_area_struct));
	if (vma0 == NULL) {
		free(mm->pgd);
		mm->pgd = NULL;
		return -1;
	}
	vma0->vm_id = VMA_DATA_ID;
	vma0->vm_start = 0;
	vma0->vm_end = 0;
	vma0->sbrk = 0;
	vma0->vm_freerg_list = NULL;
	vma0->vm_mm = mm;

	/* VMA 1: Heap segment */
	struct vm_area_struct *vma1 =
		(struct vm_area_struct *)calloc(1, sizeof(struct vm_area_struct));
	if (vma1 == NULL) {
		free(vma0);
		free(mm->pgd);
		mm->pgd = NULL;
		return -1;
	}
	vma1->vm_id = VMA_HEAP_ID;
#ifdef MM_PAGING_HEAP_GODOWN
	{
		unsigned long max_bus = (unsigned long)BIT(PAGING_CPU_BUS_WIDTH);
		unsigned long top = (caller != NULL && caller->vmemsz > 0)
			? (unsigned long)caller->vmemsz
			: 0x300000UL;
		if (top > max_bus) {
			top = max_bus;
		}
		top = (top / PAGING_PAGESZ) * PAGING_PAGESZ;
		/* Heap Go-Down: starts at top and grows downward toward 0 */
		vma1->vm_start = top;
		vma1->vm_end = top;
		vma1->sbrk = top;
	}
#else
	{
		(void)caller;
		unsigned long mid = (unsigned long)BIT(PAGING_CPU_BUS_WIDTH - 1);
		vma1->vm_start = mid;
		vma1->vm_end = mid;
		vma1->sbrk = mid;
	}
#endif
	vma1->vm_freerg_list = NULL;
	vma1->vm_mm = mm;
	vma1->vm_next = NULL;

	vma0->vm_next = vma1;
	mm->mmap = vma0;

	return 0;
}

/*
 * free_mm - Reclaim physical frames and release all VM structures of a process
 */
int free_mm(struct mm_struct *mm, struct pcb_t *caller)
{
	if (mm == NULL) {
		return -1;
	}

	if (caller != NULL) {
		free_pcb_memph(caller);
	}

	struct vm_area_struct *vma = mm->mmap;
	while (vma != NULL) {
		struct vm_rg_struct *rg = vma->vm_freerg_list;
		while (rg != NULL) {
			struct vm_rg_struct *rg_next = rg->rg_next;
			free(rg);
			rg = rg_next;
		}
		struct vm_area_struct *vma_next = vma->vm_next;
		free(vma);
		vma = vma_next;
	}
	mm->mmap = NULL;

	struct pgn_t *pg = mm->fifo_pgn;
	while (pg != NULL) {
		struct pgn_t *pg_next = pg->pg_next;
		free(pg);
		pg = pg_next;
	}
	mm->fifo_pgn = NULL;

	free(mm->pgd);
	mm->pgd = NULL;

	free(mm);
	return 0;
}

struct vm_rg_struct * init_vm_rg(unsigned long rg_start, unsigned long rg_end)
{
	struct vm_rg_struct *rgnode =
		(struct vm_rg_struct *)calloc(1, sizeof(struct vm_rg_struct));
	if (rgnode == NULL) {
		return NULL;
	}
	rgnode->rg_start = rg_start;
	rgnode->rg_end = rg_end;
	rgnode->rg_next = NULL;
	return rgnode;
}

int enlist_vm_rg_node(struct vm_rg_struct **rglist, struct vm_rg_struct *rgnode)
{
	if (rglist == NULL || rgnode == NULL) {
		return -1;
	}
	rgnode->rg_next = *rglist;
	*rglist = rgnode;
	return 0;
}

int enlist_pgn_node(struct pgn_t **plist, int pgn)
{
	if (plist == NULL) {
		return -1;
	}
	struct pgn_t *pnode = (struct pgn_t *)malloc(sizeof(struct pgn_t));
	if (pnode == NULL) {
		return -1;
	}
	pnode->pgn = pgn;
	pnode->pg_next = *plist;
	*plist = pnode;
	return 0;
}

int print_list_fp(struct framephy_struct *ifp)
{
	struct framephy_struct *fp = ifp;
	printf("print_list_fp: ");
	if (fp == NULL) {
		printf("NULL list\n");
		return -1;
	}
	printf("\n");
	while (fp != NULL) {
		printf("fp[%d]->", fp->fpn);
		fp = fp->fp_next;
	}
	printf("null\n");
	return 0;
}

int print_list_rg(struct vm_rg_struct *irg)
{
	struct vm_rg_struct *rg = irg;
	printf("print_list_rg: ");
	if (rg == NULL) {
		printf("NULL list\n");
		return -1;
	}
	printf("\n");
	while (rg != NULL) {
		if (rg->rg_start < rg->rg_end) {
			printf("rg[%lu->%lu]\n", rg->rg_start, rg->rg_end);
		}
		rg = rg->rg_next;
	}
	printf("null\n");
	return 0;
}

int print_list_vma(struct vm_area_struct *ivma)
{
	struct vm_area_struct *vma = ivma;
	printf("print_list_vma: ");
	if (vma == NULL) {
		printf("NULL list\n");
		return -1;
	}
	printf("\n");
	while (vma != NULL) {
		printf("va[id=%lu: %lu->%lu, sbrk=%lu]\n",
		       vma->vm_id, vma->vm_start, vma->vm_end, vma->sbrk);
		vma = vma->vm_next;
	}
	printf("\n");
	return 0;
}

int print_list_pgn(struct pgn_t *ip)
{
	printf("print_list_pgn: ");
	if (ip == NULL) {
		printf("NULL list\n");
		return -1;
	}
	printf("\n");
	while (ip != NULL) {
		printf("va[%d]->", ip->pgn);
		ip = ip->pg_next;
	}
	printf("null\n");
	return 0;
}

int print_pgtbl(struct pcb_t *caller, uint32_t start, uint32_t end)
{
	if (caller == NULL || caller->mm == NULL) {
		printf("NULL caller\n");
		return -1;
	}

	if (end == (uint32_t)-1) {
		start = 0;
		struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, VMA_DATA_ID);
		end = (cur_vma != NULL) ? (uint32_t)cur_vma->vm_end : 0;
	}

	uint32_t pgn_start = PAGING_PGN(start);
	uint32_t pgn_end = PAGING_PGN(end);
	if (pgn_end > PAGING_MAX_PGN) {
		pgn_end = PAGING_MAX_PGN;
	}

	printf("print_pgtbl: %u - %u\n", start, end);
	for (uint32_t pgit = pgn_start; pgit < pgn_end; pgit++) {
		printf("%08lu: %08x\n",
		       (unsigned long)(pgit * sizeof(uint32_t)),
		       caller->mm->pgd[pgit]);
	}

	return 0;
}
