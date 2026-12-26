#ifndef MM_H
#define MM_H

#include "bitops.h"
#include "common.h"

/* CPU Bus definition */
#define PAGING_CPU_BUS_WIDTH 22 /* 22-bit bus - MAX SPACE 4MB */
#define PAGING_PAGESZ        256 /* 256B page (8-bit offset) */
#define PAGING_MEMRAMSZ      BIT(20) /* 1MB default RAM */
#define PAGING_PAGE_ALIGNSZ(sz) (DIV_ROUND_UP((sz), PAGING_PAGESZ) * PAGING_PAGESZ)

#define PAGING_MEMSWPSZ      BIT(24) /* 16MB default SWAP */
#define PAGING_SWPFPN_OFFSET 5
#define PAGING_MAX_PGN       (DIV_ROUND_UP(BIT(PAGING_CPU_BUS_WIDTH), PAGING_PAGESZ))

#define PAGING_SBRK_INIT_SZ  PAGING_PAGESZ

/* PTE BIT */
#define PAGING_PTE_PRESENT_MASK BIT(31)
#define PAGING_PTE_SWAPPED_MASK BIT(30)
#define PAGING_PTE_RESERVE_MASK BIT(29)
#define PAGING_PTE_DIRTY_MASK   BIT(28)
#define PAGING_PTE_EMPTY01_MASK BIT(14)
#define PAGING_PTE_EMPTY02_MASK BIT(13)

/* PTE BIT HELPERS */
#define PAGING_PTE_SET_PRESENT(pte) ((pte) = (pte) | PAGING_PTE_PRESENT_MASK)
#define PAGING_PAGE_PRESENT(pte)    (((pte) & PAGING_PTE_PRESENT_MASK) != 0)
#define PAGING_PAGE_SWAPPED(pte)    (((pte) & PAGING_PTE_SWAPPED_MASK) != 0)
#define PAGING_PAGE_DIRTY(pte)      (((pte) & PAGING_PTE_DIRTY_MASK) != 0)

/* USRNUM */
#define PAGING_PTE_USRNUM_LOBIT 15
#define PAGING_PTE_USRNUM_HIBIT 27
/* FPN (bits 0..12 in PTE) */
#define PAGING_PTE_FPN_LOBIT    0
#define PAGING_PTE_FPN_HIBIT    12
/* SWPTYP (bits 0..4 in swapped PTE) */
#define PAGING_PTE_SWPTYP_LOBIT 0
#define PAGING_PTE_SWPTYP_HIBIT 4
/* SWPOFF (bits 5..25 in swapped PTE) */
#define PAGING_PTE_SWPOFF_LOBIT 5
#define PAGING_PTE_SWPOFF_HIBIT 25

/* PTE masks */
#define PAGING_PTE_USRNUM_MASK GENMASK(PAGING_PTE_USRNUM_HIBIT, PAGING_PTE_USRNUM_LOBIT)
#define PAGING_PTE_FPN_MASK    GENMASK(PAGING_PTE_FPN_HIBIT, PAGING_PTE_FPN_LOBIT)
#define PAGING_PTE_SWPTYP_MASK GENMASK(PAGING_PTE_SWPTYP_HIBIT, PAGING_PTE_SWPTYP_LOBIT)
#define PAGING_PTE_SWPOFF_MASK GENMASK(PAGING_PTE_SWPOFF_HIBIT, PAGING_PTE_SWPOFF_LOBIT)

/* Virtual Address OFFSET (bits 0..7) */
#define PAGING_ADDR_OFFST_LOBIT 0
#define PAGING_ADDR_OFFST_HIBIT (NBITS(PAGING_PAGESZ) - 1)

/* Virtual Address PAGE Num (bits 8..21) */
#define PAGING_ADDR_PGN_LOBIT   NBITS(PAGING_PAGESZ)
#define PAGING_ADDR_PGN_HIBIT   (PAGING_CPU_BUS_WIDTH - 1)

/* Physical Address Frame Shift */
#define PAGING_ADDR_FPN_LOBIT   NBITS(PAGING_PAGESZ)
#define PAGING_ADDR_FPN_HIBIT   (NBITS(PAGING_MEMRAMSZ) - 1)

/* Value operators */
#define SETBIT(v, mask)             ((v) = (v) | (mask))
#define CLRBIT(v, mask)             ((v) = (v) & ~(mask))
#define SETVAL(v, value, mask, offst) \
	((v) = ((v) & ~(mask)) | ((((uint32_t)(value)) << (offst)) & (mask)))
#define GETVAL(v, mask, offst)      (((v) & (mask)) >> (offst))

/* Virtual address masks */
#define PAGING_OFFST_MASK GENMASK(PAGING_ADDR_OFFST_HIBIT, PAGING_ADDR_OFFST_LOBIT)
#define PAGING_PGN_MASK   GENMASK(PAGING_ADDR_PGN_HIBIT, PAGING_ADDR_PGN_LOBIT)

/* Extract OFFSET & PGN from virtual address */
#define PAGING_OFFST(x)  GETVAL((x), PAGING_OFFST_MASK, PAGING_ADDR_OFFST_LOBIT)
#define PAGING_PGN(x)    GETVAL((x), PAGING_PGN_MASK, PAGING_ADDR_PGN_LOBIT)

/* Extract FPN, SWPOFF, SWPTYP from 32-bit PTE */
#define PAGING_FPN(pte)    GETVAL((pte), PAGING_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT)
#define PAGING_SWP(pte)    GETVAL((pte), PAGING_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT)
#define PAGING_SWPTYP(pte) GETVAL((pte), PAGING_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT)

/* Memory range operators (overflow-safe half-open intervals [a1, a2) and [b1, b2)) */
#define OVERLAP(a1, a2, b1, b2) (((a1) < (b2)) && ((b1) < (a2)))
#define INCLUDE(a1, a2, b1, b2) (((b1) >= (a1)) && ((b2) <= (a2)))

/* VM region prototypes */
struct vm_rg_struct * init_vm_rg(unsigned long rg_start, unsigned long rg_end);
int enlist_vm_rg_node(struct vm_rg_struct **rglist, struct vm_rg_struct *rgnode);
int enlist_pgn_node(struct pgn_t **pgnlist, int pgn);
int vmap_page_range(struct pcb_t *caller, unsigned long addr, int pgnum,
                    struct framephy_struct *frames, struct vm_rg_struct *ret_rg);
int vm_map_ram(struct pcb_t *caller, unsigned long astart, unsigned long aend,
               unsigned long mapstart, int incpgnum, struct vm_rg_struct *ret_rg);
int alloc_pages_range(struct pcb_t *caller, int incpgnum, struct framephy_struct **frm_lst);
int __swap_cp_page(struct memphy_struct *mpsrc, int srcfpn,
                   struct memphy_struct *mpdst, int dstfpn);
int pte_set_fpn(uint32_t *pte, int fpn);
int pte_set_swap(uint32_t *pte, int swptyp, int swpoff);
int init_pte(uint32_t *pte,
             int pre,
             int fpn,
             int drt,
             int swp,
             int swptyp,
             int swpoff);
int __alloc(struct pcb_t *caller, int vmaid, int rgid, int size, int *alloc_addr);
int __free(struct pcb_t *caller, int vmaid, int rgid);
int __read(struct pcb_t *caller, int vmaid, int rgid, int offset, BYTE *data);
int __write(struct pcb_t *caller, int vmaid, int rgid, int offset, BYTE value);
int init_mm(struct mm_struct *mm, struct pcb_t *caller);
int free_mm(struct mm_struct *mm, struct pcb_t *caller);
int free_pcb_memph(struct pcb_t *caller);

/* VM prototypes */
int pgalloc(struct pcb_t *proc, uint32_t size, uint32_t reg_index);
int pgmalloc(struct pcb_t *proc, uint32_t size, uint32_t reg_index);
int pgfree_data(struct pcb_t *proc, uint32_t reg_index);
int pgread(struct pcb_t *proc, uint32_t source, uint32_t offset, uint32_t destination);
int pgwrite(struct pcb_t *proc, BYTE data, uint32_t destination, uint32_t offset);

/* Local VM prototypes */
struct vm_rg_struct * get_symrg_byid(struct mm_struct *mm, int rgid);
int enlist_vm_freerg_list(struct mm_struct *mm, int vmaid, struct vm_rg_struct *rg_elmt);
int validate_overlap_vm_area(struct pcb_t *caller, int vmaid, unsigned long vmastart, unsigned long vmaend);
int get_free_vmrg_area(struct pcb_t *caller, int vmaid, int size, struct vm_rg_struct *newrg);
int inc_vma_limit(struct pcb_t *caller, int vmaid, int inc_sz);
int find_victim_page(struct mm_struct *mm, int *pgn);
struct vm_area_struct * get_vma_by_num(struct mm_struct *mm, int vmaid);

/* MEM/PHY prototypes */
int MEMPHY_get_freefp(struct memphy_struct *mp, int *fpn);
int MEMPHY_put_freefp(struct memphy_struct *mp, int fpn);
int MEMPHY_put_usedfp(struct memphy_struct *mp, int fpn, struct mm_struct *owner);
int MEMPHY_remove_usedfp(struct memphy_struct *mp, int fpn);
int MEMPHY_read(struct memphy_struct *mp, int addr, BYTE *value);
int MEMPHY_write(struct memphy_struct *mp, int addr, BYTE data);
int MEMPHY_dump(struct memphy_struct *mp);
int init_memphy(struct memphy_struct *mp, int max_size, int randomflg);
int free_memphy(struct memphy_struct *mp);

/* DEBUG */
int print_list_fp(struct framephy_struct *fp);
int print_list_rg(struct vm_rg_struct *rg);
int print_list_vma(struct vm_area_struct *vma);
int print_list_pgn(struct pgn_t *ip);
int print_pgtbl(struct pcb_t *ip, uint32_t start, uint32_t end);

#endif /* MM_H */
