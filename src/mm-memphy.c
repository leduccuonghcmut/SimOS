/*
 * PAGING based Memory Management
 * Memory physical module mm/mm-memphy.c
 */

#include "mm.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/*
 * MEMPHY_mv_csr - move MEMPHY cursor
 */
int MEMPHY_mv_csr(struct memphy_struct *mp, int offset)
{
	if (mp == NULL || mp->maxsz <= 0 || offset < 0) {
		return -1;
	}

	int numstep = 0;
	mp->cursor = 0;
	while (numstep < offset && numstep < mp->maxsz) {
		mp->cursor = (mp->cursor + 1) % mp->maxsz;
		numstep++;
	}
	return 0;
}

/*
 * MEMPHY_seq_read - read sequential MEMPHY device
 */
int MEMPHY_seq_read(struct memphy_struct *mp, int addr, BYTE *value)
{
	if (mp == NULL || mp->storage == NULL || value == NULL) {
		return -1;
	}
	if (mp->rdmflg) {
		return -1; /* Device is random-access, not sequential */
	}
	if (addr < 0 || addr >= mp->maxsz) {
		return -1;
	}

	MEMPHY_mv_csr(mp, addr);
	*value = mp->storage[addr];
	return 0;
}

/*
 * MEMPHY_read - read MEMPHY device
 */
int MEMPHY_read(struct memphy_struct *mp, int addr, BYTE *value)
{
	if (mp == NULL || mp->storage == NULL || value == NULL) {
		return -1;
	}
	if (addr < 0 || addr >= mp->maxsz) {
		return -1;
	}

	if (mp->rdmflg) {
		*value = mp->storage[addr];
		return 0;
	}
	return MEMPHY_seq_read(mp, addr, value);
}

/*
 * MEMPHY_seq_write - write sequential MEMPHY device
 */
int MEMPHY_seq_write(struct memphy_struct *mp, int addr, BYTE value)
{
	if (mp == NULL || mp->storage == NULL) {
		return -1;
	}
	if (mp->rdmflg) {
		return -1; /* Device is random-access, not sequential */
	}
	if (addr < 0 || addr >= mp->maxsz) {
		return -1;
	}

	MEMPHY_mv_csr(mp, addr);
	mp->storage[addr] = value;
	return 0;
}

/*
 * MEMPHY_write - write MEMPHY device
 */
int MEMPHY_write(struct memphy_struct *mp, int addr, BYTE data)
{
	if (mp == NULL || mp->storage == NULL) {
		return -1;
	}
	if (addr < 0 || addr >= mp->maxsz) {
		return -1;
	}

	if (mp->rdmflg) {
		mp->storage[addr] = data;
		return 0;
	}
	return MEMPHY_seq_write(mp, addr, data);
}

/*
 * MEMPHY_format - initialize free frame list of MEMPHY device
 */
int MEMPHY_format(struct memphy_struct *mp, int pagesz)
{
	if (mp == NULL || pagesz <= 0) {
		return -1;
	}

	int numfp = mp->maxsz / pagesz;
	if (numfp <= 0) {
		return -1;
	}

	struct framephy_struct *fst = (struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
	if (fst == NULL) {
		return -1;
	}
	fst->fpn = 0;
	fst->fp_next = NULL;
	fst->owner = NULL;
	mp->free_fp_list = fst;

	for (int iter = 1; iter < numfp; iter++) {
		struct framephy_struct *newfst =
			(struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
		if (newfst == NULL) {
			return -1;
		}
		newfst->fpn = iter;
		newfst->fp_next = NULL;
		newfst->owner = NULL;
		fst->fp_next = newfst;
		fst = newfst;
	}

	return 0;
}

int MEMPHY_get_freefp(struct memphy_struct *mp, int *retfpn)
{
	if (mp == NULL || retfpn == NULL) {
		return -1;
	}

	struct framephy_struct *fp = mp->free_fp_list;
	if (fp == NULL) {
		return -1;
	}

	*retfpn = fp->fpn;
	mp->free_fp_list = fp->fp_next;
	free(fp);

	return 0;
}

int MEMPHY_put_freefp(struct memphy_struct *mp, int fpn)
{
	if (mp == NULL || fpn < 0) {
		return -1;
	}

	struct framephy_struct *newnode =
		(struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
	if (newnode == NULL) {
		return -1;
	}

	newnode->fpn = fpn;
	newnode->owner = NULL;
	newnode->fp_next = mp->free_fp_list;
	mp->free_fp_list = newnode;

	return 0;
}

int MEMPHY_put_usedfp(struct memphy_struct *mp, int fpn, struct mm_struct *owner)
{
	if (mp == NULL || fpn < 0) {
		return -1;
	}

	struct framephy_struct *newnode =
		(struct framephy_struct *)calloc(1, sizeof(struct framephy_struct));
	if (newnode == NULL) {
		return -1;
	}

	newnode->fpn = fpn;
	newnode->owner = owner;
	newnode->fp_next = mp->used_fp_list;
	mp->used_fp_list = newnode;

	return 0;
}

int MEMPHY_remove_usedfp(struct memphy_struct *mp, int fpn)
{
	if (mp == NULL || fpn < 0) {
		return -1;
	}

	struct framephy_struct *prev = NULL;
	struct framephy_struct *curr = mp->used_fp_list;
	while (curr != NULL) {
		if (curr->fpn == fpn) {
			if (prev == NULL) {
				mp->used_fp_list = curr->fp_next;
			} else {
				prev->fp_next = curr->fp_next;
			}
			free(curr);
			return 0;
		}
		prev = curr;
		curr = curr->fp_next;
	}
	return -1;
}

int MEMPHY_dump(struct memphy_struct *mp)
{
	if (mp == NULL || mp->storage == NULL) {
		return -1;
	}

	for (int i = 0; i < mp->maxsz / 4; ++i) {
		unsigned char b0 = (unsigned char)mp->storage[i * 4];
		unsigned char b1 = (unsigned char)mp->storage[i * 4 + 1];
		unsigned char b2 = (unsigned char)mp->storage[i * 4 + 2];
		unsigned char b3 = (unsigned char)mp->storage[i * 4 + 3];

		if (b0 || b1 || b2 || b3) {
			printf("%08x: %02x%02x%02x%02x\n", i * 4, b0, b1, b2, b3);
		}
	}
	return 0;
}

/*
 * Init MEMPHY struct
 */
int init_memphy(struct memphy_struct *mp, int max_size, int randomflg)
{
	if (mp == NULL) {
		return -1;
	}

	mp->storage = NULL;
	mp->maxsz = (max_size > 0) ? max_size : 0;
	mp->free_fp_list = NULL;
	mp->used_fp_list = NULL;
	mp->rdmflg = (randomflg != 0) ? 1 : 0;
	mp->cursor = 0;

	if (mp->maxsz > 0) {
		mp->storage = (BYTE *)calloc((size_t)mp->maxsz, sizeof(BYTE));
		if (mp->storage == NULL) {
			mp->maxsz = 0;
			return -1;
		}
		MEMPHY_format(mp, PAGING_PAGESZ);
	}

	return 0;
}

/*
 * Free MEMPHY resources
 */
int free_memphy(struct memphy_struct *mp)
{
	if (mp == NULL) {
		return -1;
	}

	free(mp->storage);
	mp->storage = NULL;

	struct framephy_struct *fp = mp->free_fp_list;
	while (fp != NULL) {
		struct framephy_struct *next = fp->fp_next;
		free(fp);
		fp = next;
	}
	mp->free_fp_list = NULL;

	fp = mp->used_fp_list;
	while (fp != NULL) {
		struct framephy_struct *next = fp->fp_next;
		free(fp);
		fp = next;
	}
	mp->used_fp_list = NULL;
	mp->maxsz = 0;
	mp->cursor = 0;

	return 0;
}
