#include "timer.h"
#include <stdio.h>
#include <stdlib.h>

static pthread_t _timer;

struct timer_id_container_t {
	struct timer_id_t id;
	struct timer_id_container_t * next;
};

static struct timer_id_container_t * dev_list = NULL;

static uint64_t _time = 0;
static int timer_started = 0;
static int timer_stop = 0;
static pthread_mutex_t time_lock = PTHREAD_MUTEX_INITIALIZER;

static void * timer_routine(void * args) {
	while (1) {
		pthread_mutex_lock(&time_lock);
		int stop = timer_stop;
		uint64_t now = _time;
		pthread_mutex_unlock(&time_lock);

		if (stop) {
			break;
		}

		printf("Time slot %3lu\n", (unsigned long)now);
		int fsh = 0;
		int event = 0;

		/* Wait for all devices to complete their work in current time slot */
		struct timer_id_container_t * temp;
		for (temp = dev_list; temp != NULL; temp = temp->next) {
			pthread_mutex_lock(&temp->id.lock);
			while (!temp->id.done && !temp->id.fsh) {
				pthread_cond_wait(
					&temp->id.event_cond,
					&temp->id.lock
				);
			}
			if (temp->id.fsh) {
				fsh++;
			}
			event++;
			pthread_mutex_unlock(&temp->id.lock);
		}

		/* Advance global simulation clock */
		pthread_mutex_lock(&time_lock);
		_time++;
		pthread_mutex_unlock(&time_lock);

		/* Release all waiting devices for the next time slot */
		for (temp = dev_list; temp != NULL; temp = temp->next) {
			pthread_mutex_lock(&temp->id.lock);
			temp->id.done = 0;
			pthread_cond_signal(&temp->id.timer_cond);
			pthread_mutex_unlock(&temp->id.lock);
		}

		if (fsh == event) {
			break;
		}
	}
	pthread_exit(args);
}

void next_slot(struct timer_id_t * timer_id) {
	pthread_mutex_lock(&timer_id->lock);
	/* Notify timer that this device finished current slot */
	timer_id->done = 1;
	pthread_cond_signal(&timer_id->event_cond);

	/* Wait on the same mutex until timer resets done = 0 */
	while (timer_id->done) {
		pthread_cond_wait(
			&timer_id->timer_cond,
			&timer_id->lock
		);
	}
	pthread_mutex_unlock(&timer_id->lock);
}

uint64_t current_time(void) {
	pthread_mutex_lock(&time_lock);
	uint64_t now = _time;
	pthread_mutex_unlock(&time_lock);
	return now;
}

void start_timer(void) {
	pthread_mutex_lock(&time_lock);
	_time = 0;
	timer_stop = 0;
	timer_started = 1;
	pthread_mutex_unlock(&time_lock);
	pthread_create(&_timer, NULL, timer_routine, NULL);
}

void detach_event(struct timer_id_t * event) {
	pthread_mutex_lock(&event->lock);
	event->fsh = 1;
	pthread_cond_signal(&event->event_cond);
	pthread_mutex_unlock(&event->lock);
}

struct timer_id_t * attach_event(void) {
	if (timer_started) {
		return NULL;
	}
	struct timer_id_container_t * container =
		(struct timer_id_container_t *)malloc(
			sizeof(struct timer_id_container_t)
		);
	if (container == NULL) {
		return NULL;
	}
	container->id.done = 0;
	container->id.fsh = 0;
	pthread_cond_init(&container->id.event_cond, NULL);
	pthread_cond_init(&container->id.timer_cond, NULL);
	pthread_mutex_init(&container->id.lock, NULL);

	container->next = dev_list;
	dev_list = container;
	return &(container->id);
}

void stop_timer(void) {
	pthread_mutex_lock(&time_lock);
	timer_stop = 1;
	pthread_mutex_unlock(&time_lock);

	pthread_join(_timer, NULL);

	while (dev_list != NULL) {
		struct timer_id_container_t * temp = dev_list;
		dev_list = dev_list->next;
		pthread_cond_destroy(&temp->id.event_cond);
		pthread_cond_destroy(&temp->id.timer_cond);
		pthread_mutex_destroy(&temp->id.lock);
		free(temp);
	}

	pthread_mutex_lock(&time_lock);
	timer_started = 0;
	timer_stop = 0;
	pthread_mutex_unlock(&time_lock);
}
