// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/completion.h>
#include <linux/kthread.h>
#include <linux/delay.h>

#include "resource_manager.h"

struct resource_manager_test_context {
	struct resource_manager *manager1;
	struct resource_manager *manager2;
};

static int resource_manager_test_init(struct kunit *test)
{
	struct resource_manager *manager1= kzalloc_obj(struct resource_manager, GFP_KERNEL);
	if (!manager1) {
		pr_err("Failed to allocate memory for manager1\n");
		return -ENOMEM;
	}

	struct resource_manager *manager2 = kzalloc_obj(struct resource_manager, GFP_KERNEL);
	if (!manager2) {
		pr_err("Failed to allocate memory for manager2\n");
		kfree(manager1);
		return -ENOMEM;
	}

	int ret = resource_manager_init(&manager1);
	if (ret) {
		kfree(manager1);
		kfree(manager2);
		return ret;
	}

	ret = resource_manager_init(&manager2);
	if (ret) {
		resource_manager_clear(manager1);
		kfree(manager2);
		return ret;
	}

	struct resource_manager_test_context *ctx = kzalloc_obj(struct resource_manager_test_context, sizeof(*ctx), GFP_KERNEL);
	if (!ctx) {
		resource_manager_clear(manager1);
		resource_manager_clear(manager2);
		return -ENOMEM;
	}

	ctx->manager1 = manager1;
	ctx->manager2 = manager2;

	test->priv = ctx;

	return 0;
}

static void resource_manager_test_exit(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;

	if (ctx) {
		if (ctx->manager1)
			resource_manager_clear(ctx->manager1);

		if (ctx->manager2)
			resource_manager_clear(ctx->manager2);
		
		kfree(ctx);
	}
}

static void resource_manager_test_register(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;

	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	for (int i = 0; i < 10; i++) {
		struct registered_client *client;
		int ret = client_register(mgr, &client);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, client);
		KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
		KUNIT_EXPECT_EQ(test, client->generation_counter, 0U);
		KUNIT_EXPECT_TRUE(test, client->active);
		KUNIT_EXPECT_PTR_EQ(test, xa_load(&mgr->clients, client->client_id), client);
		u32 id = client->client_id;

		client_clear(client);
		KUNIT_EXPECT_NULL(test, xa_load(&mgr->clients, id));
	}
}

static void resource_manager_test_alloc_and_get(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct client_handler_pair {
		struct registered_client *client;
		u64 *handler;
	};

	struct client_handler_pair clients[10] = {};

	for (int i = 0; i < 10; i++) {
		int ret = client_register(mgr, &clients[i].client);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, clients[i].client);

		ret = resource_alloc(clients[i].client, "test_data", &clients[i].handler);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, clients[i].handler);
	}

	for (int i = 0; i < 10; i++) {
		struct resource_object_buffer *buffer;
		int ret = resource_get(clients[i].client, *clients[i].handler, &buffer);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, buffer);
		KUNIT_EXPECT_STREQ(test, buffer->data, "test_data");

		object_buffer_put(buffer);
		client_clear(clients[i].client);
	}
}

static void resource_manager_test_data_sizes(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	for (size_t size = 1; size < RESOURCE_OBJECT_BUFFER_MAX_SIZE; size++) {
		char *data = kmalloc(size, GFP_KERNEL);
		if (!data) {
			pr_err("Failed to allocate memory for data of size %zu\n", size);
			client_clear(client);
			return;
		}
		KUNIT_EXPECT_NOT_NULL(test, data);
		memset(data, 'A', size - 1);
		data[size - 1] = '\0';

		u64 *handler;
		ret = resource_alloc(client, data, &handler);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, handler);

		struct resource_object_buffer *buffer;
		ret = resource_get(client, *handler, &buffer);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, buffer);
		KUNIT_EXPECT_STREQ(test, buffer->data, data);

		kfree(data);
		object_buffer_put(buffer);
		resource_clear(client, *handler);
	}

	char *oversized_data = kmalloc(RESOURCE_OBJECT_BUFFER_MAX_SIZE + 1, GFP_KERNEL);
	if (!oversized_data) {
		pr_err("Failed to allocate memory for oversized data\n");
		client_clear(client);
		return;
	}
	memset(oversized_data, 'B', RESOURCE_OBJECT_BUFFER_MAX_SIZE);
	oversized_data[RESOURCE_OBJECT_BUFFER_MAX_SIZE] = '\0';
	u64 *handler;
	ret = resource_alloc(client, oversized_data, &handler);
	KUNIT_EXPECT_EQ(test, ret, -EINVAL);
	kfree(oversized_data);

	client_clear(client);
}

static void resource_manager_test_release(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct client_handler_pair {
		struct registered_client *client;
		u64 *handler;
	};

	struct client_handler_pair clients[5] = {};
	
	for (int i = 0; i < 5; i++) {
		int ret = client_register(mgr, &clients[i].client);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, clients[i].client);
	}

	for (int i = 0; i < 5; i++) {
		int ret = resource_alloc(clients[i].client, "release_test", &clients[i].handler);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, clients[i].handler);
	}

	for (int i = 0; i < 5; i++) {
		struct resource_object_buffer *buffer;
		int ret = resource_get(clients[i].client, *clients[i].handler, &buffer);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, buffer);
		KUNIT_EXPECT_STREQ(test, buffer->data, "release_test");
		object_buffer_put(buffer);
	}

	for (int i = 0; i < 5; i++) {
		int ret = resource_clear(clients[i].client, *clients[i].handler);
		KUNIT_EXPECT_EQ(test, ret, 0);
	}

	for (int i = 0; i < 5; i++) {
		struct resource_object_buffer *buffer;
		int ret = resource_get(clients[i].client, *clients[i].handler, &buffer);
		KUNIT_EXPECT_EQ(test, ret, -ENOENT);
		KUNIT_EXPECT_NULL(test, buffer);
		
		KUNIT_EXPECT_EQ(test, clients[i].client->resource_count, 0U);
		KUNIT_EXPECT_TRUE(test, xa_empty(&clients[i].client->handlers));
		client_clear(clients[i].client);
	}

	int ret = resource_manager_clear(mgr);
	KUNIT_EXPECT_EQ(test, ret, 0);

	ctx->manager1 = NULL;
}

static void resource_manager_test_invalid_inputs(struct kunit *test)
{
	struct registered_client no_manager = {};
	struct resource_object_buffer sentinel;
	struct resource_object_buffer *out_buffer;
	struct registered_client *client, *out_client = &no_manager;
	struct resource_manager *mgr;
	char oversized[RESOURCE_OBJECT_BUFFER_MAX_SIZE + 1];
	u64 dummy_handler = 0;
	u64 *out_handler;
	int ret;

	KUNIT_ASSERT_EQ(test, resource_manager_init(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, resource_manager_get(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, resource_manager_put(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, resource_manager_clear(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, client_register(NULL, &out_client), -EINVAL);
	KUNIT_ASSERT_NULL(test, out_client);
	KUNIT_ASSERT_EQ(test, client_get(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, client_put(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, client_clear(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, client_clear(&no_manager), -EINVAL);
	KUNIT_ASSERT_EQ(test, object_buffer_get(NULL), -EINVAL);
	KUNIT_ASSERT_EQ(test, object_buffer_put(NULL), -EINVAL);

	KUNIT_ASSERT_EQ(test, resource_manager_init(&mgr), 0);
	KUNIT_EXPECT_EQ(test, client_register(mgr, NULL), -EINVAL);
	ret = client_register(mgr, &client);
	KUNIT_EXPECT_EQ(test, ret, 0);
	if (ret)
		goto clear_manager;

	KUNIT_EXPECT_EQ(test, resource_alloc(client, "data", NULL), -EINVAL);
	out_handler = &dummy_handler;
	KUNIT_EXPECT_EQ(test, resource_alloc(NULL, "data", &out_handler), -EINVAL);
	KUNIT_EXPECT_NULL(test, out_handler);
	out_handler = &dummy_handler;
	KUNIT_EXPECT_EQ(test, resource_alloc(&no_manager, "data", &out_handler), -EINVAL);
	KUNIT_EXPECT_NULL(test, out_handler);
	out_handler = &dummy_handler;
	KUNIT_EXPECT_EQ(test, resource_alloc(client, NULL, &out_handler), -EINVAL);
	KUNIT_EXPECT_NULL(test, out_handler);

	memset(oversized, 'A', sizeof(oversized) - 1);
	oversized[sizeof(oversized) - 1] = '\0';
	out_handler = &dummy_handler;
	KUNIT_EXPECT_EQ(test, resource_alloc(client, oversized, &out_handler), -EINVAL);
	KUNIT_EXPECT_NULL(test, out_handler);

	KUNIT_EXPECT_EQ(test, resource_get(client, 0, NULL), -EINVAL);
	out_buffer = &sentinel;
	KUNIT_EXPECT_EQ(test, resource_get(NULL, 0, &out_buffer), -EINVAL);
	KUNIT_EXPECT_NULL(test, out_buffer);
	out_buffer = &sentinel;
	KUNIT_EXPECT_EQ(test, resource_get(client, 0, &out_buffer), -ENOENT);
	KUNIT_EXPECT_NULL(test, out_buffer);
	KUNIT_EXPECT_EQ(test, resource_clear(NULL, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_clear(&no_manager, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_clear(client, 0), -ENOENT);
	KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 0U);
	KUNIT_EXPECT_EQ(test, client_clear(client), 0);

clear_manager:
	KUNIT_EXPECT_EQ(test, resource_manager_clear(mgr), 0);
}

static void resource_manager_test_handle_reuse(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	u64 *handler1, *handler2;
	ret = resource_alloc(client, "data1", &handler1);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler1);
	
	ret = resource_alloc(client, "data2", &handler2);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler2);
	
	KUNIT_EXPECT_PTR_NE(test, handler1, handler2);

	ret = resource_clear(client, *handler1);
	KUNIT_EXPECT_EQ(test, ret, 0);

	struct resource_object_buffer *buffer;
	ret = resource_get(client, *handler1, &buffer);
	KUNIT_EXPECT_EQ(test, ret, -ENOENT);
	KUNIT_EXPECT_NULL(test, buffer);

	ret = resource_get(client, *handler2, &buffer);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, buffer);
	KUNIT_EXPECT_STREQ(test, buffer->data, "data2");

	ret = resource_clear(client, *handler2);
	KUNIT_EXPECT_EQ(test, ret, 0);

	ret = client_clear(client);
	KUNIT_EXPECT_EQ(test, ret, 0);
}

static void resource_manager_test_client_quota(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT; i++) {
		u64 *handler;
		ret = resource_alloc(client, "data", &handler);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, handler);
	}

	u64 *extra_handler;
	ret = resource_alloc(client, "extra", &extra_handler);
	KUNIT_EXPECT_EQ(test, ret, -EOVERFLOW);
	KUNIT_EXPECT_NULL(test, extra_handler);

	KUNIT_EXPECT_EQ(test, client->resource_count, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT);

	KUNIT_EXPECT_EQ(test, client_clear(client), 0);
}

static void resource_manager_test_manager_quota(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *clients[RESOURCE_MANAGER_MAX_OBJECTS / RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT];
	for (unsigned int i = 0; i < ARRAY_SIZE(clients); i++) {
		int ret = client_register(mgr, &clients[i]);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, clients[i]);
	}

	for (unsigned int i = 0; i < RESOURCE_MANAGER_MAX_OBJECTS; i++) {
		unsigned int index = i / RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT;
		u64 *handler;
		int ret = resource_alloc(clients[index], "data", &handler);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, handler);
	}

	u64 *extra_handler;
	int ret = resource_alloc(clients[0], "extra", &extra_handler);
	KUNIT_EXPECT_EQ(test, ret, -EOVERFLOW);
	KUNIT_EXPECT_NULL(test, extra_handler);

	for (unsigned int i = 0; i < ARRAY_SIZE(clients); i++)
		KUNIT_EXPECT_EQ(test, client_clear(clients[i]), 0);

	KUNIT_EXPECT_EQ(test, resource_manager_clear(mgr), 0);

	ctx->manager1 = NULL;
}

static void resource_manager_test_reference_lifetime(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	u64 *handler;
	ret = resource_alloc(client, "data", &handler);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler);

	struct resource_object_buffer *buffer;
	ret = resource_get(client, *handler, &buffer);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, buffer);

	// Clear the client while the buffer is still referenced
	KUNIT_EXPECT_EQ(test, client_clear(client), 0);
	KUNIT_EXPECT_EQ(test, resource_manager_clear(mgr), 0);

	// The buffer should still be valid
	KUNIT_EXPECT_STREQ(test, buffer->data, "data");

	object_buffer_put(buffer);

	ctx->manager1 = NULL;
}

static void resource_manager_test_client_clear_with_buffers(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	u64 *handler;
	ret = resource_alloc(client, "data", &handler);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler);

	struct resource_object_buffer *buffer;
	ret = resource_get(client, *handler, &buffer);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, buffer);

	// Clear the client while it still has allocated buffers
	KUNIT_EXPECT_EQ(test, client_clear(client), 0);

	// The manager should have no buffers after the client is cleared
	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 1U);

	object_buffer_put(buffer);

	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 0U);

	ctx->manager1 = NULL;
}

static void resource_manager_test_manager_clear_with_buffers(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	u64 *handler;
	ret = resource_alloc(client, "data", &handler);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler);

	struct resource_object_buffer *buffer;
	ret = resource_get(client, *handler, &buffer);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, buffer);

	// Clear the manager while it still has allocated buffers
	KUNIT_EXPECT_EQ(test, resource_manager_clear(mgr), 0);

	// The buffer should still be valid
	KUNIT_EXPECT_STREQ(test, buffer->data, "data");

	object_buffer_put(buffer);

	// Now the manager should have no buffers
	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 0U);

	ctx->manager1 = NULL;
}

static void resource_manager_test_client_reference_lifetime(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	u32 client_id = client->client_id;

	client_get(client);
	client_get(client);

	u64 *handler;
	ret = resource_alloc(client, "data", &handler);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler);

	struct resource_object_buffer *buffer;
	ret = resource_get(client, *handler, &buffer);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, buffer);

	// Clear the client while it still has allocated buffers
	KUNIT_EXPECT_EQ(test, client_clear(client), 0);

	// The buffer should still be valid
	KUNIT_EXPECT_STREQ(test, buffer->data, "data");
	
	object_buffer_put(buffer);

	// Now the manager should have no buffers
	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 0U);

	client_put(client);
	client_put(client);

	struct registered_client *found_client = xa_load(&mgr->clients, client_id);
	KUNIT_EXPECT_NULL(test, found_client);

	ctx->manager1 = NULL;
}

static void resource_manager_test_manager_reference_lifetime(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	resource_manager_get(mgr);
	resource_manager_get(mgr);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	u64 *handler;
	ret = resource_alloc(client, "new", &handler);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, handler);

	struct resource_object_buffer *buffer;
	ret = resource_get(client, *handler, &buffer);
	KUNIT_EXPECT_EQ(test, ret, 0);
	KUNIT_EXPECT_NOT_NULL(test, buffer);

	// Clear the manager while it still has allocated buffers
	KUNIT_EXPECT_EQ(test, resource_manager_clear(mgr), 0);

	// The buffer should still be valid
	KUNIT_EXPECT_STREQ(test, buffer->data, "new");

	object_buffer_put(buffer);

	// Now the manager should have no buffers
	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 0U);

	resource_manager_put(mgr);
	resource_manager_put(mgr);

	KUNIT_EXPECT_FALSE(test, mgr->active);

	ctx->manager1 = NULL;
}

enum resource_manager_worker_op {
	MANAGER_GET,
	MANAGER_PUT,
	MANAGER_CLEAR,
	CLIENT_REGISTER,
	CLIENT_GET,
	CLIENT_PUT,
	CLIENT_CLEAR,
	RESOURCE_ALLOC,
	RESOURCE_GET,
	RESOURCE_CLEAR,
	OBJECT_BUFFER_GET,
	OBJECT_BUFFER_PUT
};

struct resource_manager_worker {
	struct resource_manager *manager;
	struct registered_client *client;
	u64 *handler;
	struct resource_object_buffer *buffer;
	enum resource_manager_worker_op op;
	char data[256];
	int ret;
	struct completion *start;
	struct completion done;
};

static int resource_manager_worker_thread(void *data)
{
	struct resource_manager_worker *worker = data;

	wait_for_completion(worker->start);

	switch (worker->op) {
	case MANAGER_GET:
		worker->ret = resource_manager_get(worker->manager);
		break;
	case MANAGER_PUT:
		worker->ret = resource_manager_put(worker->manager);
		break;
	case MANAGER_CLEAR:
		worker->ret = resource_manager_clear(worker->manager);
		break;
	case CLIENT_REGISTER:
		worker->ret = client_register(worker->manager, &worker->client);
		break;
	case CLIENT_GET:
		worker->ret = client_get(worker->client);
		break;
	case CLIENT_PUT:
		worker->ret = client_put(worker->client);
		break;
	case CLIENT_CLEAR:
		worker->ret = client_clear(worker->client);
		break;
	case RESOURCE_ALLOC:
		worker->ret = resource_alloc(worker->client, worker->data, &worker->handler);
		break;
	case RESOURCE_GET:
		worker->ret = resource_get(worker->client, *worker->handler, &worker->buffer);
		break;
	case OBJECT_BUFFER_GET:
		worker->ret = object_buffer_get(worker->buffer);
		break;
	case OBJECT_BUFFER_PUT:
		worker->ret = object_buffer_put(worker->buffer);
		break;
	case RESOURCE_CLEAR:
		worker->ret = resource_clear(worker->client, *worker->handler);
		break;
	default:
		worker->ret = -EINVAL;
		break;
	}

	kthread_complete_and_exit(&worker->done, 0);
}

static unsigned int resource_manager_worker_run(struct resource_manager_worker *workers, size_t count)
{
	DECLARE_COMPLETION_ONSTACK(start);
	unsigned int started;

	for (started = 0; started < count; started++) {
		struct resource_manager_worker *worker = &workers[started];
		
		worker->start = &start;
		init_completion(&worker->done);
		if (IS_ERR(kthread_run(resource_manager_worker_thread, worker, "resource_manager_work/%u", started)))
			break;
	}

	complete_all(&start);
	for (unsigned int i = 0; i < started; i++) {
		wait_for_completion(&workers[i].done);
	}

	return started;
}

static void resource_manager_test_concurrent_register(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct resource_manager_worker *workers = kunit_kcalloc(test, 10, sizeof(struct resource_manager_worker), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, workers);

	for (unsigned int i = 0; i < 10; i++) {
		workers[i].manager = mgr;
		workers[i].op = CLIENT_REGISTER;
	}

	KUNIT_ASSERT_EQ(test, resource_manager_worker_run(workers, 10), 10);
	for (unsigned int i = 0; i < 10; i++) {
		KUNIT_EXPECT_EQ(test, workers[i].ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, workers[i].client);
	}

	unsigned int successful_registers = 0;
	for (unsigned int i = 0; i < 10; i++) {
		struct registered_client *client = workers[i].client;
		struct registered_client *found_client = xa_load(&mgr->clients, client->client_id);
		if (found_client == client)
			successful_registers++;
	}
	KUNIT_EXPECT_EQ(test, successful_registers, 10);

	for (unsigned int i = 0; i < 10; i++) {
		client_clear(workers[i].client);
	}
}

static void resource_manager_test_concurrent_manager_and_client_quota(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client **clients = kunit_kcalloc(test, 10, sizeof(struct registered_client *), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, clients);
	
	struct resource_manager_worker *workers = kunit_kcalloc(test, 100, sizeof(struct resource_manager_worker), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, workers);
	
	for (unsigned int i = 0; i < 10; i++) {
		int ret = client_register(mgr, &clients[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_ASSERT_NOT_NULL(test, clients[i]);
	}

	for (unsigned int i = 0; i < 100; i++) {
		workers[i].manager = mgr;
		workers[i].client = clients[i % 10];
		workers[i].op = RESOURCE_ALLOC;
		snprintf(workers[i].data, RESOURCE_OBJECT_BUFFER_MAX_SIZE, "data_%u", i);
	}

	KUNIT_ASSERT_EQ(test, resource_manager_worker_run(workers, 100), 100);
	unsigned int successful_allocs = 0;
	for (unsigned int i = 0; i < 100; i++) {
		if (workers[i].ret == 0)
			successful_allocs++;
	}
	KUNIT_EXPECT_EQ(test, successful_allocs, RESOURCE_MANAGER_MAX_OBJECTS);

	unsigned int total_buffers = 0;
	for (unsigned int i = 0; i < 10; i++) {
		total_buffers += clients[i]->resource_count;
	}
	KUNIT_EXPECT_EQ(test, total_buffers, RESOURCE_MANAGER_MAX_OBJECTS);

	for (unsigned int i = 0; i < 100; i++) {
		if (workers[i].ret == 0)
			resource_clear(workers[i].client, *workers[i].handler);
	}

	for (unsigned int i = 0; i < 10; i++) {
		KUNIT_EXPECT_EQ(test, client_clear(clients[i]), 0);
	}
}

static void resource_manager_test_concurrent_resource_get_and_clear(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);
	KUNIT_ASSERT_EQ(test, client->resource_count, 0U);
	KUNIT_ASSERT_TRUE(test, client->active);

	u64 **handlers = kunit_kcalloc(test, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT, sizeof(u64 *), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, handlers);

	struct resource_manager_worker *workers = kunit_kcalloc(test, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2, sizeof(struct resource_manager_worker), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, workers);

	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT; i++) {
		ret = resource_alloc(client, "data", &handlers[i]);
		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_ASSERT_NOT_NULL(test, handlers[i]);
	}

	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT; i++) {
		workers[i].manager = mgr;
		workers[i].client = client;
		workers[i].handler = handlers[i];
		workers[i].op = RESOURCE_GET;
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].manager = mgr;
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].client = client;
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].handler = handlers[i];
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].op = RESOURCE_CLEAR;
	}

	KUNIT_ASSERT_EQ(test, resource_manager_worker_run(workers, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2), RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2);
	unsigned int successful_gets = 0;
	unsigned int successful_clears = 0;
	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2; i++) {
		if (workers[i].op == RESOURCE_CLEAR && workers[i].ret == 0)
			successful_clears++;
		else if (workers[i].op == RESOURCE_GET && workers[i].ret == 0 && workers[i].buffer)
			successful_gets++;
	}
	KUNIT_EXPECT_EQ(test, successful_clears, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT);
	KUNIT_EXPECT_EQ(test, successful_gets, client->resource_count);
	KUNIT_EXPECT_EQ(test, successful_gets, mgr->buffer_count);

	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2; i++) {
		if (workers[i].op == RESOURCE_GET && workers[i].ret == 0 && workers[i].buffer) {
			object_buffer_put(workers[i].buffer);
			resource_clear(client, *workers[i].handler);
		}
	}

	KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
	KUNIT_EXPECT_EQ(test, mgr->buffer_count, 0U);

	KUNIT_EXPECT_EQ(test, client_clear(client), 0);
}

static void resource_manager_test_concurrent_resource_alloc_and_clear(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	KUNIT_ASSERT_NOT_NULL(test, mgr);
	KUNIT_ASSERT_TRUE(test, mgr->active);
	KUNIT_ASSERT_EQ(test, mgr->buffer_count, 0U);

	struct registered_client *client;
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);
	KUNIT_ASSERT_EQ(test, client->resource_count, 0U);
	KUNIT_ASSERT_TRUE(test, client->active);

	struct resource_manager_worker *workers = kunit_kcalloc(test, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2, sizeof(struct resource_manager_worker), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, workers);

	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT; i++) {
		workers[i].manager = mgr;
		workers[i].client = client;
		workers[i].op = RESOURCE_ALLOC;
		snprintf(workers[i].data, RESOURCE_OBJECT_BUFFER_MAX_SIZE, "data_%u", i);
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].manager = mgr;
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].client = client;
		workers[i + RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT].op = CLIENT_CLEAR;
		client_get(client);
		client_get(client); 
	}

	KUNIT_ASSERT_EQ(test, resource_manager_worker_run(workers, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2), RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2);
	unsigned int successful_allocs = 0;
	unsigned int successful_clears = 0;
	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2; i++) {
		if (workers[i].op == RESOURCE_ALLOC && workers[i].ret == 0)
			successful_allocs++;
		else if (workers[i].op == CLIENT_CLEAR && workers[i].ret == 0)
			successful_clears++;
	}

	KUNIT_EXPECT_EQ(test, successful_clears, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT);

	for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT * 2; i++) {
		if (workers[i].op == RESOURCE_ALLOC && workers[i].ret == 0 && workers[i].handler)
			resource_clear(client, *workers[i].handler);
	}

	client_clear(client);
}

#ifdef CONFIG_FAILSLAB

static void resource_manager_test_manager_init_failure(struct kunit *test)
{
	struct resource_manager *mgr;

	current->fail_nth = 1;
	int ret = resource_manager_init(&mgr);
	current->fail_nth = 0;

	KUNIT_ASSERT_EQ(test, ret, -ENOMEM);
	KUNIT_ASSERT_PTR_EQ(test, mgr, NULL);
}

static void resource_manager_test_client_register_failure(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	struct registered_client *client;

	current->fail_nth = 1;
	int ret = client_register(mgr, &client);
	current->fail_nth = 0;

	KUNIT_ASSERT_EQ(test, ret, -ENOMEM);
	KUNIT_ASSERT_PTR_EQ(test, client, NULL);
}

static void resource_manager_test_resource_alloc_failure(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct resource_manager *mgr = ctx->manager1;
	struct registered_client *client;
	u64 *handler;
	
	int ret = client_register(mgr, &client);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_NOT_NULL(test, client);

	current->fail_nth = 1; // failed alloc buffer
	ret = resource_alloc(client, "data", &handler);
	current->fail_nth = 0;
	KUNIT_ASSERT_EQ(test, ret, -ENOMEM);
	KUNIT_ASSERT_PTR_EQ(test, handler, NULL);

	current->fail_nth = 3; // failed alloc handler
	ret = resource_alloc(client, "data", &handler);
	current->fail_nth = 0;
	KUNIT_ASSERT_EQ(test, ret, -ENOMEM);
	KUNIT_ASSERT_PTR_EQ(test, handler, NULL);

	client_clear(client);
}

#endif

static struct kunit_case resource_manager_test_cases[] = {
	KUNIT_CASE(resource_manager_test_register),
	KUNIT_CASE(resource_manager_test_alloc_and_get),
	KUNIT_CASE(resource_manager_test_data_sizes),
	KUNIT_CASE(resource_manager_test_release),
	KUNIT_CASE(resource_manager_test_invalid_inputs),
	KUNIT_CASE(resource_manager_test_handle_reuse),
	KUNIT_CASE(resource_manager_test_client_quota),
	KUNIT_CASE(resource_manager_test_manager_quota),
	KUNIT_CASE(resource_manager_test_reference_lifetime),
	KUNIT_CASE(resource_manager_test_client_clear_with_buffers),
	KUNIT_CASE(resource_manager_test_manager_clear_with_buffers),
	KUNIT_CASE(resource_manager_test_client_reference_lifetime),
	KUNIT_CASE(resource_manager_test_manager_reference_lifetime),
	KUNIT_CASE(resource_manager_test_concurrent_register),
	KUNIT_CASE(resource_manager_test_concurrent_manager_and_client_quota),
	KUNIT_CASE(resource_manager_test_concurrent_resource_get_and_clear),
	KUNIT_CASE(resource_manager_test_concurrent_resource_alloc_and_clear),
	#ifdef CONFIG_FAILSLAB
	KUNIT_CASE(resource_manager_test_manager_init_failure),
	KUNIT_CASE(resource_manager_test_client_register_failure),
	KUNIT_CASE(resource_manager_test_resource_alloc_failure),
	#endif
	{}
};


static struct kunit_suite resource_manager_test_suite = {
	.name = "resource_manager",
	.init = resource_manager_test_init,
	.exit = resource_manager_test_exit,
	.test_cases = resource_manager_test_cases,
};

kunit_test_suite(resource_manager_test_suite);

MODULE_LICENSE("GPL");
