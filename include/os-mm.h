#ifndef OSMM_H
#define OSMM_H

#include <stdint.h>

#define PAGING_MAX_MMSWP 4 /* max number of supported swap spaces */
#define PAGING_MAX_SYMTBL_SZ 30

#define VMA_DATA_ID 0
#define VMA_HEAP_ID 1

typedef char BYTE;
typedef uint32_t addr_t;

struct pgn_t {
   int pgn;
   struct pgn_t *pg_next;
};

/*
 * Memory region struct
 */
struct vm_rg_struct {
   unsigned long rg_start;
   unsigned long rg_end;
   int vmaid;
   struct vm_rg_struct *rg_next;
};

/*
 * Memory area struct
 */
struct vm_area_struct {
   unsigned long vm_id;
   unsigned long vm_start;
   unsigned long vm_end;

   unsigned long sbrk;
   struct mm_struct *vm_mm;
   struct vm_rg_struct *vm_freerg_list;
   struct vm_area_struct *vm_next;
};

/*
 * Memory management struct
 */
struct mm_struct {
   uint32_t *pgd;

   struct vm_area_struct *mmap;

   /* Currently we support a fixed number of symbols */
   struct vm_rg_struct symrgtbl[PAGING_MAX_SYMTBL_SZ];

   /* FIFO queue of resident pages for page replacement */
   struct pgn_t *fifo_pgn;
};

/*
 * FRAME/MEM PHY struct
 */
struct framephy_struct {
   int fpn;
   struct framephy_struct *fp_next;

   /* Owner mm_struct of allocated frame */
   struct mm_struct *owner;
};

struct memphy_struct {
   /* Basic field of data and size */
   BYTE *storage;
   int maxsz;

   /* Sequential device fields */
   int rdmflg;
   int cursor;

   /* Management structure */
   struct framephy_struct *free_fp_list;
   struct framephy_struct *used_fp_list;
};

#endif /* OSMM_H */
