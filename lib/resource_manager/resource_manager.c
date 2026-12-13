// SPDX-License-Identifier: GPL-2.0-only

#include "resource_manager.h"

int resource_manager_init(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return -EINVAL;
	}

	xa_init(&manager->clients);
	manager->buffer_count = 0;
	manager->client_count = 0;
	kref_init(&manager->refcount);
	manager->active = true;
	mutex_init(&manager->lock);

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

int resource_manager_put(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return -EINVAL;
	}

	kref_put(&manager->refcount, resource_manager_release);

	return 0;
}

void resource_manager_release(struct kref *ref)
{
	struct resource_manager *manager = container_of(ref, struct resource_manager, refcount);

	mutex_lock(&manager->lock);
	xa_for_each(&manager->clients, id, client) {
		xa_erase(&manager->clients, id);
		client_put(client);
		client->manager = NULL;
	}
	xa_destroy(&manager->clients);
	mutex_unlock(&manager->lock);
	
	kfree(manager);
}

int resource_manager_clear(struct resource_manager *manager)
{
	if (!manager) {
		pr_err("resource_manager is NULL\n");
		return -EINVAL;
	}

	mutex_lock(&manager->lock);
	manager->active = false;
	mutex_unlock(&manager->lock);
	manager_put(manager);

	return 0;
}

int client_register(struct resource_manager *manager, struct registered_client *client)
{
	if (!manager || !client) {
		pr_err("resource_manager or registered_client is NULL\n");
		return -EINVAL;
	}

	if (!manager->active) {
		pr_err("resource_manager is not active\n");
		return -EINVAL;
	}

	client->resource_count = 0;
	client->generation_counter = 0;
	client->active = true;
	xa_init(&client->handlers);
	client->manager = manager;
	kref_init(&client->refcount);
	mutex_init(&client->lock);

	mutex_lock(&manager->lock);
	int ret = xa_alloc(&manager->clients, &client->client_id, client, GFP_KERNEL);

	mutex_unlock(&manager->lock);

	if (ret < 0) {
		pr_err("Failed to store xarray entry for registered_client\n");
		return ret;
	}

	client_get(client);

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

void client_release(struct kref *ref)
{
	struct registered_client *client = container_of(ref, struct registered_client, refcount);

	mutex_lock(&client->lock);
	xa_for_each(&client->handlers, id, buffer) {
		xa_erase(&client->handlers, id);
		object_buffer_put(buffer);
	}
	xa_destroy(&client->handlers);
	mutex_unlock(&client->lock);

	kfree(client);
}

int client_put(struct registered_client *client)
{
	if (!client) {
		pr_err("registered_client is NULL\n");
		return -EINVAL;
	}

	kref_put(&client->refcount, client_release);
	
	return 0;
}

int client_clear(struct registered_client *client)
{
	if (!client) {
		pr_err("client is NULL\n");
		return -EINVAL;
	}

	struct resource_manager *manager = client->manager;
	
	if (!manager) {
		mutex_lock(&client->lock);
	} else {
		mutex_lock(&manager->lock);
		xa_erase(&manager->clients, client->client_id);
		manager->client_count--;
		manager->buffer_count -= client->resource_count;
		client->manager = NULL;
	}

	client->active = false;
	client_put(client);
	
	if (!manager) {
		mutex_unlock(&client->lock);
	} else {
		mutex_unlock(&manager->lock);
	}


	return 0;
}

int resource_alloc(struct registered_client *client, const char *data, u64 *out_handler)
{
	if (!client || !client->manager || !data || !out_handler) {
		pr_err("client manager or data or out_handler is NULL\n");
		return -EINVAL;
	}

	if(!client->active) {
		pr_err("client is not active\n");
		return -EINVAL;
	}

	if (strlen(data) >= RESOURCE_OBJECT_BUFFER_MAX_SIZE) {
		pr_err("data exceeds maximum size\n");
		return -EINVAL;
	}

	struct resource_object_buffer *buffer = kzalloc_obj(*buffer, GFP_KERNEL);

	if (!buffer) {
		pr_err("Failed to allocate memory for resource_object_buffer\n");
		return -ENOMEM;
	}

	strscpy(buffer->data, data, RESOURCE_OBJECT_BUFFER_MAX_SIZE);
	kref_init(&buffer->refcount);

	struct resource_manager *manager = client->manager;

	mutex_lock(&manager->lock);

	if (manager->buffer_count >= RESOURCE_MANAGER_MAX_OBJECTS || client->resource_count >= RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT) {
		mutex_unlock(&manager->lock);
		kfree(buffer);
		pr_err("Maximum number of resource objects reached\n");
		return -ENOMEM;
	}

	buffer->generation = client->generation_counter++;

	u32 id;

	int ret = xa_alloc(&manager->buffers, &id, buffer, GFP_KERNEL);

	if (ret < 0) {
		client->generation_counter--;
		mutex_unlock(&manager->lock);
		kfree(buffer);
		pr_err("Failed to allocate xarray entry for resource_object_buffer\n");
		return ret;
	}

	manager->buffer_count++;
	client->resource_count++;

	mutex_unlock(&manager->lock);

	*out_handler = ((u64)buffer->generation << 32) | id;

	return 0;
}

int resource_get(struct registered_client *client, u64 handler, struct resource_object_buffer **out_buffer)
{
	if (!client || !out_buffer) {
		pr_err("client or out_buffer is NULL\n");
		return -EINVAL;
	}

	if (!client->active) {
		pr_err("client is not active\n");
		return -EINVAL;
	}

	u32 id = (u32)(handler & 0xFFFFFFFF);
	u32 generation = (u32)(handler >> 32);

	struct resource_object_buffer *buffer;

	mutex_lock(&client->lock);

	buffer = xa_load(&client->handlers, id);
	if (!buffer) {
		mutex_unlock(&client->lock);
		pr_err("Resource object buffer not found for get\n");
		return -ENOENT;
	}

	if (buffer->generation != generation) {
		mutex_unlock(&client->lock);
		pr_err("Resouce object buffer not found for get\n");
		return -EINVAL;
	}

	kref_get(&buffer->refcount);
	*out_buffer = buffer;
	mutex_unlock(&client->lock);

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

void object_buffer_release(struct kref *ref)
{
	struct resource_object_buffer *buffer = container_of(ref, struct resource_object_buffer, refcount);

	kfree(buffer);
}

int object_buffer_put(struct resource_object_buffer *buffer)
{
	if (!buffer) {
		pr_err("buffer is NULL\n");
		return -EINVAL;
	}

	kref_put(&buffer->refcount, object_buffer_release);
	return 0;
}



