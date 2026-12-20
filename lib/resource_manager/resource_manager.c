// SPDX-License-Identifier: GPL-2.0-only

#include "resource_manager.h"

#include <linux/slab.h>
#include <linux/errno.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/container_of.h>

/
int resource_manager_init(struct resource_manager **out_manager)
{
	if (!out_manager) {
		pr_err("out_manager is NULL\n");
		return -EINVAL;
	}

	struct resource_manager *manager = kzalloc_obj(struct resource_manager, GFP_KERNEL);

	if (!manager) {
		pr_err("Failed to allocate memory for resource_manager\n");
		*out_manager = NULL;
		return -ENOMEM;
	}

	xa_init_flags(&manager->clients, XA_FLAGS_ALLOC);
	manager->buffer_count = 0;
	kref_init(&manager->refcount);
	manager->active = true;
	mutex_init(&manager->lock);

	*out_manager = manager;

	return 0;
}

int resource_manager_get(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return -EINVAL;
	}

	kref_get(&manager->refcount);

	return 0;
}

static void resource_manager_release(struct kref *ref)
{
	struct resource_manager *manager = container_of(ref, struct resource_manager, refcount);

	kfree(manager);
}

int resource_manager_put(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return -EINVAL;
	}

	kref_put(&manager->refcount, resource_manager_release);

	// manager = NULL;

	return 0;
}

static void client_teardown(struct registered_client *client)
{
	if (!client || !client->manager) {
		pr_err("client or manager is NULL\n");
		return;
	}

	struct resource_manager *manager = client->manager;

	mutex_lock(&manager->lock);
	mutex_lock(&client->lock);

	if (!client->active) {
		mutex_unlock(&client->lock);
		mutex_unlock(&manager->lock);
		return;
	}

	client->active = false;

	struct registered_client *found = xa_load(&manager->clients, client->client_id);

	if (found == client)
		xa_erase(&manager->clients, client->client_id);

	mutex_unlock(&client->lock);
	mutex_unlock(&manager->lock);

	while (true) {
		unsigned long id = 0;

		mutex_lock(&client->lock);

		struct resource_object_buffer *buffer = xa_find(&client->handlers, &id, UINT_MAX, XA_PRESENT);

		if (!buffer) {
			mutex_unlock(&client->lock);
			break;
		}

		xa_erase(&client->handlers, id);

		mutex_unlock(&client->lock);

		object_buffer_put(buffer);
	}

	client_put(client);
}

static void resource_manager_teardown(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return;
	}

	mutex_lock(&manager->lock);

	if (!manager->active) {
		mutex_unlock(&manager->lock);
		return;
	}

	manager->active = false;

	mutex_unlock(&manager->lock);

	while (true) {
		unsigned long id = 0;

		mutex_lock(&manager->lock);

		struct registered_client *client = xa_find(&manager->clients, &id, UINT_MAX, XA_PRESENT);

		if (!client) {
			mutex_unlock(&manager->lock);
			break;
		}

		xa_erase(&manager->clients, id);

		mutex_unlock(&manager->lock);

		client_teardown(client);
	}

}

int resource_manager_clear(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return -EINVAL;
	}

	resource_manager_teardown(manager);
	resource_manager_put(manager);

	return 0;
}

int client_register(struct resource_manager *manager, struct registered_client **out_client)
{
	if (!out_client) {
		pr_err("out_client is NULL\n");
		return -EINVAL;
	}

	if (!manager) {
		pr_err("resource_manager is NULL\n");
		*out_client = NULL;
		return -EINVAL;
	}

	struct registered_client *client = kzalloc_obj(struct registered_client, GFP_KERNEL);

	if (!client) {
		pr_err("failed allocation memory for client");
		*out_client = NULL;
		return -ENOMEM;
	}

	client->resource_count = 0;
	client->generation_counter = 0;
	client->active = true;
	xa_init_flags(&client->handlers, XA_FLAGS_ALLOC);
	client->manager = manager;
	kref_init(&client->refcount);
	mutex_init(&client->lock);

	mutex_lock(&manager->lock);

	if (!manager->active) {
		mutex_unlock(&manager->lock);
		pr_err("resource_manager is not active\n");
		kfree(client);
		*out_client = NULL;
		return -EINVAL;
	}

	int ret = xa_alloc(&manager->clients, &client->client_id, client, xa_limit_32b, GFP_KERNEL);

	if (ret < 0) {
		mutex_unlock(&manager->lock);
		pr_err("Failed to store xarray entry for registered_client\n");
		kfree(client);
		*out_client = NULL;
		return ret;
	}

	resource_manager_get(manager);
	client_get(client);

	mutex_unlock(&manager->lock);

	*out_client = client;

	return 0;
}

int client_get(struct registered_client *client)
{
	if (!client) {
		pr_err("registered_client is NULL\n");
		return -EINVAL;
	}

	kref_get(&client->refcount);

	return 0;
}

static void client_release(struct kref *ref)
{
	struct registered_client *client = container_of(ref, struct registered_client, refcount);

	resource_manager_put(client->manager);

	kfree(client);
}

int client_put(struct registered_client *client)
{
	if (!client) {
		pr_err("registered_client is NULL\n");
		return -EINVAL;
	}

	kref_put(&client->refcount, client_release);

	// client = NULL;

	return 0;
}

int client_clear(struct registered_client *client)
{
	if (!client || !client->manager) {
		pr_err("client or manager is NULL\n");
		return -EINVAL;
	}

	client_teardown(client);
	client_put(client);

	return 0;
}

int resource_alloc(struct registered_client *client, const char *data, u64 **out_handler)
{
	if (!out_handler) {
		pr_err("out_handler is NULL\n");
		return -EINVAL;
	}

	if (!client || !client->manager || !data) {
		pr_err("client or manager or data is NULL\n");
		*out_handler = NULL;
		return -EINVAL;
	}

	if (strlen(data) >= RESOURCE_OBJECT_BUFFER_MAX_SIZE) {
		pr_err("data exceeds maximum size\n");
		*out_handler = NULL;
		return -EINVAL;
	}

	struct resource_object_buffer *buffer = kzalloc_obj(*buffer, GFP_KERNEL);

	if (!buffer) {
		pr_err("Failed to allocate memory for resource_object_buffer\n");
		*out_handler = NULL;
		return -ENOMEM;
	}

	strscpy(buffer->data, data, RESOURCE_OBJECT_BUFFER_MAX_SIZE);
	buffer->client = client;
	buffer->active = true;
	kref_init(&buffer->refcount);

	u64 *handler = kzalloc_obj(u64, GFP_KERNEL);

	if (!handler) {
		pr_err("Failed to allocate memory for handler\n");
		kfree(buffer);
		*out_handler = NULL;
		return -ENOMEM;
	}

	struct resource_manager *manager = client->manager;

	mutex_lock(&manager->lock);
	mutex_lock(&client->lock);

	if (!client->active || !manager->active) {
		mutex_unlock(&client->lock);
		mutex_unlock(&manager->lock);
		pr_err("client or manager is not active\n");
		kfree(buffer);
		kfree(handler);
		*out_handler = NULL;
		return -EINVAL;
	}

	if (manager->buffer_count >= RESOURCE_MANAGER_MAX_OBJECTS || client->resource_count >= RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT) {
		mutex_unlock(&client->lock);
		mutex_unlock(&manager->lock);
		pr_err("Maximum number of resource objects reached\n");
		kfree(buffer);
		kfree(handler);
		*out_handler = NULL;
		return -EOVERFLOW;
	}

	buffer->generation = client->generation_counter++;

	u32 id;

	int ret = xa_alloc(&client->handlers, &id, buffer, xa_limit_32b, GFP_KERNEL);

	if (ret < 0) {
		client->generation_counter--;
		mutex_unlock(&client->lock);
		mutex_unlock(&manager->lock);
		pr_err("Failed to allocate xarray entry for resource_object_buffer\n");
		kfree(buffer);
		kfree(handler);
		*out_handler = NULL;
		return ret;
	}

	manager->buffer_count++;
	client->resource_count++;

	client_get(client);

	*handler = ((u64)buffer->generation << 32) | id;

	mutex_unlock(&client->lock);
	mutex_unlock(&manager->lock);

	*out_handler = handler;

	return 0;
}

int resource_get(struct registered_client *client, u64 handler, struct resource_object_buffer **out_buffer)
{
	if (!out_buffer) {
		pr_err("out_buffer is NULL\n");
		return -EINVAL;
	}

	if (!client) {
		pr_err("client is NULL\n");
		*out_buffer = NULL;
		return -EINVAL;
	}

	u32 id = (u32)(handler & 0xFFFFFFFF);
	u32 generation = (u32)(handler >> 32);

	struct resource_object_buffer *buffer;

	mutex_lock(&client->lock);

	if (!client->active) {
		mutex_unlock(&client->lock);
		pr_err("client is not active\n");
		*out_buffer = NULL;
		return -EINVAL;
	}

	buffer = xa_load(&client->handlers, id);
	if (!buffer || buffer->generation != generation) {
		mutex_unlock(&client->lock);
		pr_err("Resource object buffer not found for get\n");
		*out_buffer = NULL;
		return -ENOENT;
	}

	object_buffer_get(buffer);

	mutex_unlock(&client->lock);

	*out_buffer = buffer;

	return 0;
}

int object_buffer_get(struct resource_object_buffer *buffer)
{
	if (!buffer) {
		pr_err("buffer is NULL\n");
		return -EINVAL;
	}

	kref_get(&buffer->refcount);

	return 0;
}

static void object_buffer_release(struct kref *ref)
{
	struct resource_object_buffer *buffer = container_of(ref, struct resource_object_buffer, refcount);

	mutex_lock(&buffer->client->manager->lock);
	mutex_lock(&buffer->client->lock);
	buffer->client->manager->buffer_count--;
	buffer->client->resource_count--;
	mutex_unlock(&buffer->client->lock);
	mutex_unlock(&buffer->client->manager->lock);

	client_put(buffer->client);

	kfree(buffer);
}

int object_buffer_put(struct resource_object_buffer *buffer)
{
	if (!buffer) {
		pr_err("buffer is NULL\n");
		return -EINVAL;
	}

	kref_put(&buffer->refcount, object_buffer_release);

	// buffer = NULL;

	return 0;
}

int resource_clear(struct registered_client *client, u64 handler)
{
	if (!client || !client->manager) {
		pr_err("client or manager is NULL\n");
		return -EINVAL;
	}

	u32 id = (u32)(handler & 0xFFFFFFFF);
	u32 generation = (u32)(handler >> 32);

	struct resource_manager *manager = client->manager;

	mutex_lock(&manager->lock);
	mutex_lock(&client->lock);

	struct resource_object_buffer *buffer = xa_load(&client->handlers, id);

	if (!buffer || buffer->generation != generation || !buffer->active) {
		mutex_unlock(&client->lock);
		mutex_unlock(&manager->lock);
		pr_err("Resource object buffer not found for clear\n");
		return -ENOENT;
	}

	buffer->active = false;
	xa_erase(&client->handlers, id);

	mutex_unlock(&client->lock);
	mutex_unlock(&manager->lock);

	object_buffer_put(buffer);

	return 0;
}

