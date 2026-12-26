#include "cpu.h"
#include "timer.h"
#include "sched.h"
#include "loader.h"
#include "mm.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int time_slot;
static int num_cpus;
static int done = 0;
static pthread_mutex_t done_lock = PTHREAD_MUTEX_INITIALIZER;

static int is_loader_done(void) {
	pthread_mutex_lock(&done_lock);
	int d = done;
	pthread_mutex_unlock(&done_lock);
	return d;
}

static void set_loader_done(void) {
	pthread_mutex_lock(&done_lock);
	done = 1;
	pthread_mutex_unlock(&done_lock);
}

#ifdef MM_PAGING
static int memramsz;
static int memswpsz[PAGING_MAX_MMSWP];
#ifdef MM_PAGING_HEAP_GODOWN
static uint32_t vmemsz;
#endif

struct mmpaging_ld_args {
	uint32_t vmemsz;
	struct memphy_struct *mram;
	struct memphy_struct **mswp;
	struct memphy_struct *active_mswp;
	struct timer_id_t *timer_id;
};
#endif

static struct ld_args {
	char ** path;
	unsigned long * start_time;
#ifdef MLQ_SCHED
	unsigned long * prio;
	int * has_prio;
#endif
} ld_processes;
int num_processes;

struct cpu_args {
	struct timer_id_t * timer_id;
	int id;
};

static void free_pcb(struct pcb_t * proc) {
	if (proc == NULL) {
		return;
	}
#ifdef MM_PAGING
	if (proc->mm != NULL) {
		free_mm(proc->mm, proc);
		proc->mm = NULL;
	}
#endif
	if (proc->code != NULL) {
		free(proc->code->text);
		free(proc->code);
	}
	if (proc->page_table != NULL) {
		for (int i = 0; i < proc->page_table->size; i++) {
			free(proc->page_table->table[i].next_lv);
		}
		free(proc->page_table);
	}
	free(proc);
}

static void * cpu_routine(void * args) {
	struct timer_id_t * timer_id = ((struct cpu_args *)args)->timer_id;
	int id = ((struct cpu_args *)args)->id;
	int time_left = 0;
	struct pcb_t * proc = NULL;

	while (1) {
		if (proc == NULL) {
			proc = get_proc();
			if (proc == NULL) {
				if (is_loader_done()) {
					printf("\tCPU %d stopped\n", id);
					break;
				}
				next_slot(timer_id);
				continue;
			}
			time_left = 0;
		} else if (proc->pc == proc->code->size) {
			printf("\tCPU %d: Processed %2d has finished\n",
				id, proc->pid);
			free_pcb(proc);
			proc = get_proc();
			time_left = 0;
		} else if (time_left == 0) {
			printf("\tCPU %d: Put process %2d to run queue\n",
				id, proc->pid);
			put_proc(proc);
			proc = get_proc();
		}

		if (proc == NULL && is_loader_done()) {
			printf("\tCPU %d stopped\n", id);
			break;
		} else if (proc == NULL) {
			next_slot(timer_id);
			continue;
		} else if (time_left == 0) {
			printf("\tCPU %d: Dispatched process %2d\n",
				id, proc->pid);
			time_left = time_slot;
		}

		run(proc);
		time_left--;
		next_slot(timer_id);
	}
	detach_event(timer_id);
	pthread_exit(NULL);
}

static void * ld_routine(void * args) {
#ifdef MM_PAGING
	struct memphy_struct * mram = ((struct mmpaging_ld_args *)args)->mram;
	struct memphy_struct ** mswp = ((struct mmpaging_ld_args *)args)->mswp;
	struct memphy_struct * active_mswp = ((struct mmpaging_ld_args *)args)->active_mswp;
	struct timer_id_t * timer_id = ((struct mmpaging_ld_args *)args)->timer_id;
#else
	struct timer_id_t * timer_id = (struct timer_id_t *)args;
#endif
	int i = 0;
	printf("ld_routine\n");
	while (i < num_processes) {
		struct pcb_t * proc = load(ld_processes.path[i]);
#ifdef MLQ_SCHED
		if (ld_processes.has_prio[i]) {
			proc->prio = (uint32_t)ld_processes.prio[i];
		} else {
			proc->prio = proc->priority;
		}
		if (proc->prio >= (uint32_t)MAX_PRIO) {
			proc->prio = (uint32_t)(MAX_PRIO - 1);
		}
#endif
		while (current_time() < ld_processes.start_time[i]) {
			next_slot(timer_id);
		}
#ifdef MM_PAGING
		proc->mm = (struct mm_struct *)calloc(1, sizeof(struct mm_struct));
#ifdef MM_PAGING_HEAP_GODOWN
		proc->vmemsz = ((struct mmpaging_ld_args *)args)->vmemsz;
#endif
		proc->mram = mram;
		proc->mswp = mswp;
		proc->active_mswp = active_mswp;
		init_mm(proc->mm, proc);
#endif
		printf("\tLoaded a process at %s, PID: %u PRIO: %u\n",
			ld_processes.path[i], proc->pid,
#ifdef MLQ_SCHED
			proc->prio
#else
			proc->priority
#endif
		);
		add_proc(proc);
		free(ld_processes.path[i]);
		i++;
		next_slot(timer_id);
	}
	free(ld_processes.path);
	free(ld_processes.start_time);
#ifdef MLQ_SCHED
	free(ld_processes.prio);
	free(ld_processes.has_prio);
#endif
	set_loader_done();
	detach_event(timer_id);
	pthread_exit(NULL);
}

static void parse_process_line(const char * line, int idx) {
	char proc_name[100];
	unsigned long start_t = 0;
	unsigned long prio_val = 0;
	int matched = sscanf(line, "%lu %99s %lu", &start_t, proc_name, &prio_val);
	if (matched < 2) {
		fprintf(stderr, "Malformed process config line %d: %s\n", idx, line);
		exit(1);
	}
	ld_processes.start_time[idx] = start_t;
	ld_processes.path[idx] = (char *)malloc(sizeof(char) * 128);
	snprintf(ld_processes.path[idx], 128, "input/proc/%s", proc_name);
#ifdef MLQ_SCHED
	if (matched == 3) {
		ld_processes.prio[idx] = prio_val;
		ld_processes.has_prio[idx] = 1;
	} else {
		ld_processes.prio[idx] = 0;
		ld_processes.has_prio[idx] = 0;
	}
#endif
}

static void read_config(const char * path) {
	FILE * file = fopen(path, "r");
	if (file == NULL) {
		fprintf(stderr, "Cannot find configure file at %s\n", path);
		exit(1);
	}

	char line[256];
	if (fgets(line, sizeof(line), file) == NULL ||
	    sscanf(line, "%d %d %d", &time_slot, &num_cpus, &num_processes) != 3) {
		fprintf(stderr, "Malformed header in config file %s\n", path);
		fclose(file);
		exit(1);
	}

	ld_processes.path = (char **)calloc((size_t)num_processes, sizeof(char *));
	ld_processes.start_time = (unsigned long *)calloc((size_t)num_processes, sizeof(unsigned long));
#ifdef MLQ_SCHED
	ld_processes.prio = (unsigned long *)calloc((size_t)num_processes, sizeof(unsigned long));
	ld_processes.has_prio = (int *)calloc((size_t)num_processes, sizeof(int));
#endif

#ifdef MM_PAGING
	/* Default memory configuration (backward-compatible with legacy inputs) */
	memramsz = 0x100000;
	memswpsz[0] = 0x1000000;
	for (int sit = 1; sit < PAGING_MAX_MMSWP; sit++) {
		memswpsz[sit] = 0;
	}
#ifdef MM_PAGING_HEAP_GODOWN
	vmemsz = 0x300000;
#endif
#endif

	int proc_idx = 0;
	int checked_mem_line = 0;

	while (proc_idx < num_processes && fgets(line, sizeof(line), file) != NULL) {
		/* Skip blank lines */
		char probe[16];
		if (sscanf(line, "%15s", probe) != 1) {
			continue;
		}

		if (!checked_mem_line) {
			checked_mem_line = 1;
#if defined(MM_PAGING) && !defined(MM_FIXED_MEMSZ)
			int r = 0, s0 = 0, s1 = 0, s2 = 0, s3 = 0;
			unsigned int v = 0;
			int n = sscanf(line, "%d %d %d %d %d %u", &r, &s0, &s1, &s2, &s3, &v);
			if (n >= 5) {
				memramsz = r;
				memswpsz[0] = s0;
				memswpsz[1] = s1;
				memswpsz[2] = s2;
				memswpsz[3] = s3;
#ifdef MM_PAGING_HEAP_GODOWN
				if (n == 6) {
					vmemsz = v;
				}
#endif
				continue;
			}
			/* Check for single-number TLB size line (e.g., os_1_tlbsz_singleCPU_mlq) */
			int tlb_dummy = 0;
			char extra[16];
			if (sscanf(line, "%d %15s", &tlb_dummy, extra) == 1) {
				continue;
			}
#endif
		}

		parse_process_line(line, proc_idx);
		proc_idx++;
	}

	num_processes = proc_idx;
	fclose(file);
}

int main(int argc, char * argv[]) {
	if (argc != 2) {
		printf("Usage: os [path to configure file]\n");
		return 1;
	}

	char path[256];
	FILE * probe = fopen(argv[1], "r");
	if (probe != NULL) {
		fclose(probe);
		snprintf(path, sizeof(path), "%s", argv[1]);
	} else {
		snprintf(path, sizeof(path), "input/%s", argv[1]);
	}
	read_config(path);

	pthread_t * cpu = (pthread_t *)malloc((size_t)num_cpus * sizeof(pthread_t));
	struct cpu_args * args = (struct cpu_args *)malloc((size_t)num_cpus * sizeof(struct cpu_args));
	pthread_t ld;

	/* Init timer */
	for (int i = 0; i < num_cpus; i++) {
		args[i].timer_id = attach_event();
		args[i].id = i;
	}
	struct timer_id_t * ld_event = attach_event();
	start_timer();

#ifdef MM_PAGING
	int rdmflag = 1; /* Random access memory */
	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
	struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];

	init_memphy(&mram, memramsz, rdmflag);
	for (int sit = 0; sit < PAGING_MAX_MMSWP; sit++) {
		init_memphy(&mswp[sit], memswpsz[sit], rdmflag);
		mswp_ptrs[sit] = &mswp[sit];
	}

	struct mmpaging_ld_args *mm_ld_args =
		(struct mmpaging_ld_args *)calloc(1, sizeof(struct mmpaging_ld_args));
	mm_ld_args->timer_id = ld_event;
	mm_ld_args->mram = &mram;
	mm_ld_args->mswp = mswp_ptrs;
#ifdef MM_PAGING_HEAP_GODOWN
	mm_ld_args->vmemsz = vmemsz;
#endif
	mm_ld_args->active_mswp = &mswp[0];
#endif

	init_scheduler();

#ifdef MM_PAGING
	pthread_create(&ld, NULL, ld_routine, (void *)mm_ld_args);
#else
	pthread_create(&ld, NULL, ld_routine, (void *)ld_event);
#endif
	for (int i = 0; i < num_cpus; i++) {
		pthread_create(&cpu[i], NULL, cpu_routine, (void *)&args[i]);
	}

	for (int i = 0; i < num_cpus; i++) {
		pthread_join(cpu[i], NULL);
	}
	pthread_join(ld, NULL);

	stop_timer();
	finish_scheduler();

#ifdef MM_PAGING
	free(mm_ld_args);
	free_memphy(&mram);
	for (int sit = 0; sit < PAGING_MAX_MMSWP; sit++) {
		free_memphy(&mswp[sit]);
	}
#endif
	free(cpu);
	free(args);

	return 0;
}
