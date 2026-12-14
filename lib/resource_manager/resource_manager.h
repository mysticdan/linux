/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef _LINUX_RESOURCE_MANAGER_H
#define _LINUX_RESOURCE_MANAGER_H

#include <linux/types.h>
#include <linux/xarray.h>
#include <linux/kref.h>
#include <linux/mutex.h>
#include <linux/atomic.h>

#define RESOURCE_MANAGER_MAX_OBJECTS 64
#define RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT 16
#define RESOURCE_OBJECT_BUFFER_MAX_SIZE 256

struct resource_manager {
	struct xarray clients;
	u32 buffer_count;
	u32 client_count;
	bool active;
	
	struct kref refcount;
	struct mutex lock;
};

struct registered_client {
	u32 client_id;
	u32 resource_count;
	u32 generation_counter;
	bool active;

	struct xarray handlers;

	struct resource_manager *manager;

	struct kref refcount;
	struct mutex lock;
};

struct resource_object_buffer {
	u32 generation;
	char data[RESOURCE_MANAGER_MAX_SIZE];

	struct kref refcount;
};

int resource_manager_init(struct resource_manager *manager);
int resource_manager_get(struct resource_manager *manager);
void resource_manager_release(struct kref *ref);
int resource_manager_put(struct resource_manager *manager);
int resource_manager_clear(struct resource_manager *manager);
int client_register(struct resource_manager *manager, struct registered_client **out_client);
int client_get(struct registered_client *client);
void client_release(struct kref *ref);
int client_put(struct registered_client *client);
int client_clear(struct registered_client *client);
int resource_alloc(struct registered_client *client, const char *data, u64 **out_handler);
int resource_get(struct registered_client *client, u64 handler, struct resource_object_buffer **out_buffer);
int object_buffer_get(struct resource_object_buffer *buffer);
void object_buffer_release(struct kref *ref);
int object_buffer_put(struct resource_object_buffer *buffer);
int resource_clear(struct registered_client *client, u64 handler);


#endif