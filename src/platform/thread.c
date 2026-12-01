/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Threads, mutexes and condition variables over POSIX threads, which macOS
 * and Linux both provide. pthread functions return an error number instead
 * of setting errno. Creation can fail for lack of resources and reports it;
 * lock, unlock, wait and signal fail only when the caller misuses them,
 * which is an internal error.
 */

#include <pthread.h>
#include <stddef.h>
#include <unistd.h>

#include "core/internal.h"
#include "platform/platform.h"

static void	*thread_trampoline(void *record);

unsigned int
cm2_cpu_count(void)
{
	long online;

	online = sysconf(_SC_NPROCESSORS_ONLN);
	if (online < 1)
		return (1);
	if (online > 4096)
		return (4096);
	return ((unsigned int)online);
}

cm2_status_t
cm2_thread_start(cm2_thread_t *thread, cm2_thread_entry_t *entry,
    void *argument, cm2_error_t *error)
{
	int result;

	/* The new thread reads entry and argument, so set them first. */
	thread->entry = entry;
	thread->argument = argument;
	result = pthread_create(&thread->handle, NULL, thread_trampoline,
	    thread);
	if (result != 0)
		return (cm2_error_set_errno(error, result,
		    "cannot start a thread"));
	return (CM2_OK);
}

static void *
thread_trampoline(void *record)
{
	cm2_thread_t *thread = record;

	thread->entry(thread->argument);
	return (NULL);
}

void
cm2_thread_join(cm2_thread_t *thread)
{
	if (pthread_join(thread->handle, NULL) != 0)
		cm2_fatal("pthread_join failed");
}

cm2_status_t
cm2_mutex_init(cm2_mutex_t *mutex, cm2_error_t *error)
{
	int result;

	result = pthread_mutex_init(&mutex->handle, NULL);
	if (result != 0)
		return (cm2_error_set_errno(error, result,
		    "cannot create a mutex"));
	return (CM2_OK);
}

void
cm2_mutex_destroy(cm2_mutex_t *mutex)
{
	if (pthread_mutex_destroy(&mutex->handle) != 0)
		cm2_fatal("pthread_mutex_destroy failed");
}

void
cm2_mutex_lock(cm2_mutex_t *mutex)
{
	if (pthread_mutex_lock(&mutex->handle) != 0)
		cm2_fatal("pthread_mutex_lock failed");
}

void
cm2_mutex_unlock(cm2_mutex_t *mutex)
{
	if (pthread_mutex_unlock(&mutex->handle) != 0)
		cm2_fatal("pthread_mutex_unlock failed");
}

cm2_status_t
cm2_cond_init(cm2_cond_t *cond, cm2_error_t *error)
{
	int result;

	result = pthread_cond_init(&cond->handle, NULL);
	if (result != 0)
		return (cm2_error_set_errno(error, result,
		    "cannot create a condition variable"));
	return (CM2_OK);
}

void
cm2_cond_destroy(cm2_cond_t *cond)
{
	if (pthread_cond_destroy(&cond->handle) != 0)
		cm2_fatal("pthread_cond_destroy failed");
}

void
cm2_cond_wait(cm2_cond_t *cond, cm2_mutex_t *mutex)
{
	if (pthread_cond_wait(&cond->handle, &mutex->handle) != 0)
		cm2_fatal("pthread_cond_wait failed");
}

void
cm2_cond_signal(cm2_cond_t *cond)
{
	if (pthread_cond_signal(&cond->handle) != 0)
		cm2_fatal("pthread_cond_signal failed");
}

void
cm2_cond_broadcast(cm2_cond_t *cond)
{
	if (pthread_cond_broadcast(&cond->handle) != 0)
		cm2_fatal("pthread_cond_broadcast failed");
}
