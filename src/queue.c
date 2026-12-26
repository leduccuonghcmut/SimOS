#include <stdio.h>
#include <stdlib.h>
#include "queue.h"

int empty(struct queue_t * q) {
	if (q == NULL) {
		return 1;
	}
	return (q->size == 0);
}

int enqueue(struct queue_t * q, struct pcb_t * proc) {
	if (q == NULL || proc == NULL) {
		return -1;
	}
	if (q->size >= MAX_QUEUE_SIZE) {
		fprintf(stderr, "Error: Queue is full (size=%d)\n", q->size);
		return -1;
	}
	q->proc[q->size] = proc;
	q->size++;
	return 0;
}

struct pcb_t * dequeue(struct queue_t * q) {
	if (empty(q)) {
		return NULL;
	}

#ifdef MLQ_SCHED
	struct pcb_t * proc = q->proc[0];
	for (int i = 0; i < q->size - 1; i++) {
		q->proc[i] = q->proc[i + 1];
	}
	q->proc[q->size - 1] = NULL;
	q->size--;
	return proc;
#else
	int best_idx = 0;
	for (int i = 1; i < q->size; i++) {
		if (q->proc[i]->priority < q->proc[best_idx]->priority) {
			best_idx = i;
		}
	}
	struct pcb_t * proc = q->proc[best_idx];
	for (int i = best_idx; i < q->size - 1; i++) {
		q->proc[i] = q->proc[i + 1];
	}
	q->proc[q->size - 1] = NULL;
	q->size--;
	return proc;
#endif
}
