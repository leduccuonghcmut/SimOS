#include "loader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t avail_pid = 1;

#define OPT_CALC   "calc"
#define OPT_ALLOC  "alloc"
#define OPT_FREE   "free"
#define OPT_READ   "read"
#define OPT_WRITE  "write"
#ifdef MM_PAGING
#define OPT_MALLOC "malloc"
#endif

static enum ins_opcode_t get_opcode(const char * opt) {
	if (!strcmp(opt, OPT_CALC)) {
		return CALC;
	} else if (!strcmp(opt, OPT_ALLOC)) {
		return ALLOC;
#ifdef MM_PAGING
	} else if (!strcmp(opt, OPT_MALLOC)) {
		return MALLOC;
#endif
	} else if (!strcmp(opt, OPT_FREE)) {
		return FREE;
	} else if (!strcmp(opt, OPT_READ)) {
		return READ;
	} else if (!strcmp(opt, OPT_WRITE)) {
		return WRITE;
	} else {
		fprintf(stderr, "Unknown opcode: %s\n", opt);
		exit(1);
	}
}

struct pcb_t * load(const char * path) {
	FILE * file = fopen(path, "r");
	if (file == NULL) {
		fprintf(stderr, "Cannot find process description at '%s'\n", path);
		exit(1);
	}

	struct pcb_t * proc = (struct pcb_t *)calloc(1, sizeof(struct pcb_t));
	if (proc == NULL) {
		fclose(file);
		exit(1);
	}
	proc->pid = avail_pid++;
	proc->page_table = (struct page_table_t *)calloc(1, sizeof(struct page_table_t));
	proc->bp = PAGE_SIZE;
	proc->pc = 0;

	proc->code = (struct code_seg_t *)calloc(1, sizeof(struct code_seg_t));
	if (fscanf(file, "%u %u", &proc->priority, &proc->code->size) != 2) {
		fprintf(stderr, "Malformed process header in '%s'\n", path);
		fclose(file);
		exit(1);
	}

	proc->code->text = (struct inst_t *)calloc(
		proc->code->size, sizeof(struct inst_t)
	);

	char opcode[16];
	uint32_t loaded = 0;
	for (uint32_t i = 0; i < proc->code->size; i++) {
		if (fscanf(file, "%15s", opcode) != 1) {
			break;
		}
		proc->code->text[i].opcode = get_opcode(opcode);
		switch (proc->code->text[i].opcode) {
		case CALC:
			break;
		case ALLOC:
			if (fscanf(file, "%u %u", &proc->code->text[i].arg_0,
			           &proc->code->text[i].arg_1) != 2) {
				fprintf(stderr, "Malformed ALLOC in '%s'\n", path);
				fclose(file);
				exit(1);
			}
			break;
#ifdef MM_PAGING
		case MALLOC:
			if (fscanf(file, "%u %u", &proc->code->text[i].arg_0,
			           &proc->code->text[i].arg_1) != 2) {
				fprintf(stderr, "Malformed MALLOC in '%s'\n", path);
				fclose(file);
				exit(1);
			}
			break;
#endif
		case FREE:
			if (fscanf(file, "%u", &proc->code->text[i].arg_0) != 1) {
				fprintf(stderr, "Malformed FREE in '%s'\n", path);
				fclose(file);
				exit(1);
			}
			break;
		case READ:
		case WRITE:
			if (fscanf(file, "%u %u %u",
			           &proc->code->text[i].arg_0,
			           &proc->code->text[i].arg_1,
			           &proc->code->text[i].arg_2) != 3) {
				fprintf(stderr, "Malformed READ/WRITE in '%s'\n", path);
				fclose(file);
				exit(1);
			}
			break;
		default:
			fprintf(stderr, "Opcode: %s\n", opcode);
			fclose(file);
			exit(1);
		}
		loaded++;
	}
	/* Clamp code->size to actual number of instructions present in file */
	proc->code->size = loaded;

	fclose(file);
	return proc;
}
