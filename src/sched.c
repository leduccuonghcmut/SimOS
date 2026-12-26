#include "queue.h"
#include "sched.h"
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>

static struct queue_t ready_queue;
static struct queue_t run_queue;
static pthread_mutex_t queue_lock;

#ifdef MLQ_SCHED
static struct queue_t mlq_ready_queue[MAX_PRIO];
static int slot[MAX_PRIO];

static void reset_mlq_slots_locked(void) {
	for (int i = 0; i < MAX_PRIO; i++) {
		slot[i] = MAX_PRIO - i;
	}
}
#endif

int queue_empty(void) {
	int is_empty = 1;
	pthread_mutex_lock(&queue_lock);
#ifdef MLQ_SCHED
	for (int prio = 0; prio < MAX_PRIO; prio++) {
		if (!empty(&mlq_ready_queue[prio])) {
			is_empty = 0;
			break;
		}
	}
#endif
	if (is_empty) {
		is_empty = (empty(&ready_queue) && empty(&run_queue));
	}
	pthread_mutex_unlock(&queue_lock);
	return is_empty ? 1 : -1;
}

void init_scheduler(void) {
#ifdef MLQ_SCHED
	for (int i = 0; i < MAX_PRIO; i++) {
		mlq_ready_queue[i].size = 0;
		slot[i] = MAX_PRIO - i;
	}
#endif
	ready_queue.size = 0;
	run_queue.size = 0;
	pthread_mutex_init(&queue_lock, NULL);
}

void finish_scheduler(void) {
	pthread_mutex_destroy(&queue_lock);
}

#ifdef MLQ_SCHED
/*
 * Multi-Level Queue (MLQ) policy:
 * Each priority queue i in [0, MAX_PRIO - 1] receives (MAX_PRIO - i) slots
 * per scheduling round. Higher priority queues (smaller i) are dispatched first
 * while they still have remaining slots; once all non-empty queues have
 * exhausted their slots, all slots are replenished for a new round.
 */
struct pcb_t * get_mlq_proc(void) {
	struct pcb_t * proc = NULL;

	pthread_mutex_lock(&queue_lock);

	int has_exhausted_nonempty = 0;
	for (int i = 0; i < MAX_PRIO; i++) {
		if (empty(&mlq_ready_queue[i])) {
			continue;
		}
		if (slot[i] > 0) {
			proc = dequeue(&mlq_ready_queue[i]);
			slot[i]--;
			break;
		}
		has_exhausted_nonempty = 1;
	}

	if (proc == NULL && has_exhausted_nonempty) {
		reset_mlq_slots_locked();
		for (int i = 0; i < MAX_PRIO; i++) {
			if (!empty(&mlq_ready_queue[i]) && slot[i] > 0) {
				proc = dequeue(&mlq_ready_queue[i]);
				slot[i]--;
				break;
			}
		}
	}

	pthread_mutex_unlock(&queue_lock);
	return proc;
}

void put_mlq_proc(struct pcb_t * proc) {
	if (proc == NULL) {
		return;
	}
	uint32_t prio = (proc->prio < (uint32_t)MAX_PRIO) ? proc->prio : (uint32_t)(MAX_PRIO - 1);
	pthread_mutex_lock(&queue_lock);
	enqueue(&mlq_ready_queue[prio], proc);
	pthread_mutex_unlock(&queue_lock);
}

void add_mlq_proc(struct pcb_t * proc) {
	if (proc == NULL) {
		return;
	}
	uint32_t prio = (proc->prio < (uint32_t)MAX_PRIO) ? proc->prio : (uint32_t)(MAX_PRIO - 1);
	pthread_mutex_lock(&queue_lock);
	enqueue(&mlq_ready_queue[prio], proc);
	pthread_mutex_unlock(&queue_lock);
}

struct pcb_t * get_proc(void) {
	return get_mlq_proc();
}

void put_proc(struct pcb_t * proc) {
	put_mlq_proc(proc);
}

void add_proc(struct pcb_t * proc) {
	add_mlq_proc(proc);
}
#else
struct pcb_t * get_proc(void) {
	struct pcb_t * proc = NULL;
	pthread_mutex_lock(&queue_lock);
	if (empty(&ready_queue)) {
		while (!empty(&run_queue)) {
			enqueue(&ready_queue, dequeue(&run_queue));
		}
	}
	proc = dequeue(&ready_queue);
	pthread_mutex_unlock(&queue_lock);
	return proc;
}

void put_proc(struct pcb_t * proc) {
	if (proc == NULL) {
		return;
	}
	pthread_mutex_lock(&queue_lock);
	enqueue(&run_queue, proc);
	pthread_mutex_unlock(&queue_lock);
}

void add_proc(struct pcb_t * proc) {
	if (proc == NULL) {
		return;
	}
	pthread_mutex_lock(&queue_lock);
	enqueue(&ready_queue, proc);
	pthread_mutex_unlock(&queue_lock);
}
#endif
