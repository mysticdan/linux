// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/resource.h>
#include <kunit/test.h>
#include <linux/completion.h>
#include <linux/kthread.h>
#include <linux/string.h>

#include "resource_manager.h"

struct resource_manager_test_context {
	struct resource_manager manager;
	struct resource_manager other;
};

static int resource_manager_test_init(struct kunit *test)
{
	struct resource_manager_test_context *ctx;
	int ret;

	ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ret = resource_manager_init(&ctx->manager);
	if (ret)
		return ret;

	test->priv = ctx;
	return resource_manager_init(&ctx->other);
}

static void resource_manager_test_cleanup(struct resource_manager *manager)
{
	struct registered_client *client;
	unsigned long id;

	xa_for_each(&manager->clients, id, client)
		unregister_client(client);
	xa_destroy(&manager->clients);
}

static void resource_manager_test_exit(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;

	if (ctx) {
		resource_manager_test_cleanup(&ctx->manager);
		resource_manager_test_cleanup(&ctx->other);
	}
}

static struct resource_manager *test_manager(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;

	return &ctx->manager;
}

static struct registered_client *test_register_client(struct kunit *test, struct resource_manager *manager)
{
	struct registered_client *client;

	client = kunit_kzalloc(test, sizeof(*client), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, client);
	KUNIT_ASSERT_EQ(test, register_client(manager, client), 0);

	return client;
}

static void test_put_buffer(void *data)
{
	object_buffer_put(data);
}

static struct resource_object_buffer *
test_get_buffer(struct kunit *test, struct registered_client *client, u64 handler)
{
	struct resource_object_buffer *buffer = NULL;

	KUNIT_ASSERT_EQ(test, resource_get(client, handler, &buffer), 0);
	KUNIT_ASSERT_NOT_NULL(test, buffer);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, test_put_buffer, buffer), 0);

	return buffer;
}

static void resource_manager_test_register(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *clients[5];
	u32 id;

	KUNIT_EXPECT_TRUE(test, xa_empty(&manager->clients));
	KUNIT_EXPECT_EQ(test, manager->client_count, 0U);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, 0U);

	for (unsigned int i = 0; i < ARRAY_SIZE(clients); i++) {
		struct registered_client *client = test_register_client(test, manager);

		clients[i] = client;
		KUNIT_EXPECT_PTR_EQ(test, xa_load(&manager->clients, client->client_id), client);
		KUNIT_EXPECT_PTR_EQ(test, client->manager, manager);
		KUNIT_EXPECT_TRUE(test, xa_empty(&client->handlers));
		KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
		KUNIT_EXPECT_EQ(test, client->generation_counter, 0U);
		for (unsigned int j = 0; j < i; j++)
			KUNIT_EXPECT_NE(test, client->client_id, clients[j]->client_id);
	}

	KUNIT_EXPECT_EQ(test, manager->client_count, ARRAY_SIZE(clients));

	id = clients[2]->client_id;
	KUNIT_ASSERT_EQ(test, unregister_client(clients[2]), 0);
	KUNIT_EXPECT_NULL(test, xa_load(&manager->clients, id));
	KUNIT_EXPECT_NULL(test, clients[2]->manager);
	KUNIT_EXPECT_EQ(test, unregister_client(clients[2]), -ENOENT);

	KUNIT_ASSERT_EQ(test, register_client(manager, clients[2]), 0);
	KUNIT_EXPECT_EQ(test, clients[2]->client_id, id);
	KUNIT_EXPECT_EQ(test, manager->client_count, ARRAY_SIZE(clients));

	for (unsigned int i = 0; i < ARRAY_SIZE(clients); i++)
		KUNIT_EXPECT_EQ(test, unregister_client(clients[i]), 0);

	KUNIT_EXPECT_TRUE(test, xa_empty(&manager->clients));
	KUNIT_EXPECT_EQ(test, manager->client_count, 0U);
}

static void resource_manager_test_alloc_and_get(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	u64 handlers[RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT];
	char data[20];
	unsigned int seen = 0;
	struct resource_object_buffer *buffer;
	unsigned long id;

	for (unsigned int i = 0; i < ARRAY_SIZE(handlers); i++) {
		snprintf(data, sizeof(data), "buffer %u", i);
		KUNIT_ASSERT_EQ(test, resource_alloc(client, data, &handlers[i]), 0);
	}
	strscpy(data, "changed");

	KUNIT_EXPECT_EQ(test, manager->buffer_count, ARRAY_SIZE(handlers));
	KUNIT_EXPECT_EQ(test, client->resource_count, ARRAY_SIZE(handlers));

	for (unsigned int i = 0; i < ARRAY_SIZE(handlers); i++) {
		char expected[20];

		buffer = test_get_buffer(test, client, handlers[i]);
		snprintf(expected, sizeof(expected), "buffer %u", i);
		KUNIT_EXPECT_STREQ(test, buffer->data, expected);
		KUNIT_EXPECT_EQ(test, buffer->generation, upper_32_bits(handlers[i]));
		KUNIT_EXPECT_EQ(test, kref_read(&buffer->refcount), 2U);
		kunit_release_action(test, test_put_buffer, buffer);
		KUNIT_EXPECT_EQ(test, kref_read(&buffer->refcount), 1U);
	}

	xa_for_each(&client->handlers, id, buffer)
		seen++;
	KUNIT_EXPECT_EQ(test, seen, ARRAY_SIZE(handlers));
}

static void resource_manager_test_data_sizes(struct kunit *test)
{
	struct registered_client *client = test_register_client(test, test_manager(test));
	char data[RESOURCE_OBJECT_BUFFER_MAX_SIZE + 1];
	char expected[RESOURCE_OBJECT_BUFFER_MAX_SIZE];
	size_t lengths[] = { 0, sizeof(expected) - 1, sizeof(expected) };

	for (unsigned int i = 0; i < ARRAY_SIZE(lengths); i++) {
		struct resource_object_buffer *buffer;
		size_t len = lengths[i];
		u64 handler;

		memset(data, 'a', len);
		data[len] = '\0';
		KUNIT_ASSERT_EQ(test, resource_alloc(client, data, &handler), 0);
		buffer = test_get_buffer(test, client, handler);
		len = min(len, sizeof(expected) - 1);
		memset(expected, 'a', len);
		expected[len] = '\0';
		KUNIT_EXPECT_MEMEQ(test, buffer->data, expected, len + 1);
	}
}

static void resource_manager_test_release(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	u64 handlers[7];

	for (unsigned int i = 0; i < ARRAY_SIZE(handlers); i++)
		KUNIT_ASSERT_EQ(test, resource_alloc(client, "data", &handlers[i]), 0);

	for (unsigned int i = 0; i < ARRAY_SIZE(handlers); i += 3)
		KUNIT_EXPECT_EQ(test, resource_release(client, handlers[i]), 0);

	KUNIT_EXPECT_EQ(test, manager->buffer_count, 4U);
	KUNIT_EXPECT_EQ(test, client->resource_count, 4U);

	for (unsigned int i = 0; i < ARRAY_SIZE(handlers); i++) {
		if (i % 3) {
			struct resource_object_buffer *buffer;

			buffer = test_get_buffer(test, client, handlers[i]);
			KUNIT_EXPECT_STREQ(test, buffer->data, "data");
			KUNIT_EXPECT_EQ(test, resource_release(client, handlers[i]), 0);
		} else {
			struct resource_object_buffer *buffer = NULL;

			KUNIT_EXPECT_EQ(test, resource_get(client, handlers[i], &buffer), -ENOENT);
			KUNIT_EXPECT_NULL(test, buffer);
			KUNIT_EXPECT_EQ(test, resource_release(client, handlers[i]), -ENOENT);
		}
	}

	KUNIT_EXPECT_TRUE(test, xa_empty(&client->handlers));
	KUNIT_EXPECT_EQ(test, manager->buffer_count, 0U);
	KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
}

static void resource_manager_test_invalid_inputs(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	struct resource_object_buffer sentinel;
	struct resource_object_buffer *out = &sentinel;
	u64 handler = U64_MAX;

	KUNIT_EXPECT_EQ(test, resource_manager_init(NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, register_client(NULL, client), -EINVAL);
	KUNIT_EXPECT_EQ(test, register_client(manager, NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, unregister_client(NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_alloc(NULL, "data", &handler), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_alloc(client, NULL, &handler), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_alloc(client, "data", NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_get(NULL, 0, &out), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_get(client, 0, NULL), -EINVAL);
	KUNIT_EXPECT_EQ(test, resource_release(NULL, 0), -EINVAL);
	KUNIT_EXPECT_EQ(test, object_buffer_put(NULL), -EINVAL);

	KUNIT_EXPECT_EQ(test, resource_get(client, 0, &out), -ENOENT);
	KUNIT_EXPECT_EQ(test, resource_release(client, 0), -ENOENT);
	KUNIT_EXPECT_EQ(test, handler, U64_MAX);
	KUNIT_EXPECT_PTR_EQ(test, out, &sentinel);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, 0U);
	KUNIT_EXPECT_EQ(test, manager->client_count, 1U);
}

static void resource_manager_test_handle_reuse(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	struct resource_object_buffer *old, *new, *out = NULL;
	u64 old_handler, new_handler;

	KUNIT_ASSERT_EQ(test, resource_alloc(client, "old", &old_handler), 0);
	old = test_get_buffer(test, client, old_handler);
	KUNIT_ASSERT_EQ(test, resource_release(client, old_handler), 0);
	KUNIT_ASSERT_EQ(test, resource_alloc(client, "new", &new_handler), 0);

	KUNIT_EXPECT_EQ(test, lower_32_bits(old_handler), lower_32_bits(new_handler));
	KUNIT_EXPECT_NE(test, upper_32_bits(old_handler), upper_32_bits(new_handler));
	KUNIT_EXPECT_EQ(test, resource_get(client, old_handler, &out), -EINVAL);
	KUNIT_EXPECT_NULL(test, out);
	KUNIT_EXPECT_EQ(test, resource_release(client, old_handler), -EINVAL);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, 1U);
	KUNIT_EXPECT_EQ(test, client->resource_count, 1U);

	new = test_get_buffer(test, client, new_handler);
	KUNIT_EXPECT_PTR_NE(test, old, new);
	KUNIT_EXPECT_STREQ(test, old->data, "old");
	KUNIT_EXPECT_STREQ(test, new->data, "new");
}

static void resource_manager_test_reference_lifetime(struct kunit *test)
{
	struct registered_client *client = test_register_client(test, test_manager(test));
	struct resource_object_buffer *first, *second, *missing = NULL;
	u64 handler;

	KUNIT_ASSERT_EQ(test, resource_alloc(client, "retained", &handler), 0);
	first = test_get_buffer(test, client, handler);
	second = test_get_buffer(test, client, handler);
	KUNIT_EXPECT_PTR_EQ(test, first, second);
	KUNIT_EXPECT_EQ(test, kref_read(&first->refcount), 3U);

	KUNIT_ASSERT_EQ(test, resource_release(client, handler), 0);
	KUNIT_EXPECT_EQ(test, resource_get(client, handler, &missing), -ENOENT);
	KUNIT_EXPECT_NULL(test, missing);
	KUNIT_EXPECT_EQ(test, kref_read(&first->refcount), 2U);
	kunit_release_action(test, test_put_buffer, first);
	KUNIT_EXPECT_EQ(test, kref_read(&second->refcount), 1U);
	KUNIT_EXPECT_STREQ(test, second->data, "retained");
}

static void resource_manager_test_unregister_with_buffers(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	struct registered_client *peer = test_register_client(test, manager);
	struct resource_object_buffer *held, *missing = NULL;
	u64 handler, spare, peer_handler;

	KUNIT_ASSERT_EQ(test, resource_alloc(client, "retained", &handler), 0);
	KUNIT_ASSERT_EQ(test, resource_alloc(client, "discarded", &spare), 0);
	KUNIT_ASSERT_EQ(test, resource_alloc(peer, "peer", &peer_handler), 0);
	held = test_get_buffer(test, client, handler);

	KUNIT_ASSERT_EQ(test, unregister_client(client), 0);
	KUNIT_EXPECT_TRUE(test, xa_empty(&client->handlers));
	KUNIT_EXPECT_NULL(test, xa_load(&manager->clients, client->client_id));
	KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, 1U);
	KUNIT_EXPECT_EQ(test, manager->client_count, 1U);
	KUNIT_EXPECT_EQ(test, resource_get(client, handler, &missing), -ENOENT);
	KUNIT_EXPECT_NULL(test, missing);
	KUNIT_EXPECT_EQ(test, kref_read(&held->refcount), 1U);
	KUNIT_EXPECT_STREQ(test, held->data, "retained");
	KUNIT_EXPECT_STREQ(test, test_get_buffer(test, peer, peer_handler)->data, "peer");
}

static void resource_manager_test_isolation(struct kunit *test)
{
	struct resource_manager_test_context *ctx = test->priv;
	struct registered_client *first = test_register_client(test, &ctx->manager);
	struct registered_client *peer = test_register_client(test, &ctx->manager);
	struct registered_client *other = test_register_client(test, &ctx->other);
	struct resource_object_buffer *missing = NULL;
	u64 first_handler, peer_handler, other_handler;

	KUNIT_ASSERT_EQ(test, resource_alloc(first, "first", &first_handler), 0);
	KUNIT_EXPECT_EQ(test, resource_get(peer, first_handler, &missing), -ENOENT);
	KUNIT_EXPECT_EQ(test, resource_get(other, first_handler, &missing), -ENOENT);
	KUNIT_EXPECT_NULL(test, missing);

	KUNIT_ASSERT_EQ(test, resource_alloc(peer, "peer", &peer_handler), 0);
	KUNIT_ASSERT_EQ(test, resource_alloc(other, "other", &other_handler), 0);
	KUNIT_EXPECT_EQ(test, first_handler, peer_handler);
	KUNIT_EXPECT_EQ(test, first_handler, other_handler);
	KUNIT_EXPECT_EQ(test, first->client_id, other->client_id);
	KUNIT_EXPECT_STREQ(test, test_get_buffer(test, first, first_handler)->data, "first");
	KUNIT_EXPECT_EQ(test, resource_release(first, first_handler), 0);
	KUNIT_EXPECT_STREQ(test, test_get_buffer(test, peer, peer_handler)->data, "peer");
	KUNIT_EXPECT_STREQ(test, test_get_buffer(test, other, other_handler)->data, "other");
	KUNIT_EXPECT_EQ(test, ctx->manager.buffer_count, 1U);
	KUNIT_EXPECT_EQ(test, ctx->other.buffer_count, 1U);
}

static void resource_manager_test_client_quota(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	u64 handlers[RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT];
	u64 extra = U64_MAX;

	for (unsigned int i = 0; i < ARRAY_SIZE(handlers); i++)
		KUNIT_ASSERT_EQ(test, resource_alloc(client, "data", &handlers[i]), 0);

	KUNIT_EXPECT_EQ(test, resource_alloc(client, "extra", &extra), -ENOMEM);
	KUNIT_EXPECT_EQ(test, extra, U64_MAX);
	KUNIT_EXPECT_EQ(test, client->generation_counter, ARRAY_SIZE(handlers));
	KUNIT_EXPECT_EQ(test, client->resource_count, ARRAY_SIZE(handlers));
	KUNIT_EXPECT_EQ(test, manager->buffer_count, ARRAY_SIZE(handlers));

	KUNIT_ASSERT_EQ(test, resource_release(client, handlers[0]), 0);
	KUNIT_EXPECT_EQ(test, resource_alloc(client, "extra", &extra), 0);
	KUNIT_EXPECT_EQ(test, client->resource_count, ARRAY_SIZE(handlers));
	KUNIT_EXPECT_EQ(test, manager->buffer_count, ARRAY_SIZE(handlers));
}

#define CLIENTS_TO_FILL_MANAGER \
	DIV_ROUND_UP(RESOURCE_MANAGER_MAX_OBJECTS, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT)

static void resource_manager_test_manager_quota(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *clients[CLIENTS_TO_FILL_MANAGER];
	struct registered_client *extra = test_register_client(test, manager);
	u64 handler;

	for (unsigned int i = 0; i < ARRAY_SIZE(clients); i++)
		clients[i] = test_register_client(test, manager);

	for (unsigned int i = 0; i < RESOURCE_MANAGER_MAX_OBJECTS; i++) {
		unsigned int index = i / RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT;

		KUNIT_ASSERT_EQ(test, resource_alloc(clients[index], "data", &handler), 0);
	}

	handler = U64_MAX;
	KUNIT_EXPECT_EQ(test, resource_alloc(extra, "extra", &handler), -ENOMEM);
	KUNIT_EXPECT_EQ(test, handler, U64_MAX);
	KUNIT_EXPECT_EQ(test, extra->resource_count, 0U);
	KUNIT_EXPECT_EQ(test, extra->generation_counter, 0U);
	KUNIT_EXPECT_TRUE(test, xa_empty(&extra->handlers));
	KUNIT_EXPECT_EQ(test, manager->buffer_count, RESOURCE_MANAGER_MAX_OBJECTS);

	KUNIT_ASSERT_EQ(test, unregister_client(clients[0]), 0);
	KUNIT_EXPECT_EQ(test, manager->buffer_count,
			RESOURCE_MANAGER_MAX_OBJECTS - RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT);
	KUNIT_EXPECT_EQ(test, resource_alloc(extra, "extra", &handler), 0);
	KUNIT_EXPECT_EQ(test, extra->resource_count, 1U);
}

enum resource_test_op {
	TEST_REGISTER,
	TEST_ALLOC,
	TEST_GET,
	TEST_RELEASE,
	TEST_UNREGISTER,
};

struct resource_test_worker {
	struct resource_manager *manager;
	struct registered_client *client;
	struct completion *ready;
	struct completion *start;
	struct completion done;
	enum resource_test_op op;
	u64 handler;
	unsigned int allocated;
	int ret;
};

static int resource_test_check_data(struct registered_client *client, u64 handler)
{
	struct resource_object_buffer *buffer = NULL;
	int ret;

	ret = resource_get(client, handler, &buffer);
	if (ret)
		return ret;
	if (!buffer)
		return -EINVAL;

	ret = strcmp(buffer->data, "thread") ? -EINVAL : 0;
	object_buffer_put(buffer);
	return ret;
}

static int resource_test_thread(void *data)
{
	struct resource_test_worker *work = data;

	complete(work->ready);
	wait_for_completion(work->start);

	switch (work->op) {
	case TEST_REGISTER:
		work->ret = register_client(work->manager, work->client);
		break;
	case TEST_ALLOC:
		for (unsigned int i = 0; i < RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT; i++) {
			u64 handler;

			work->ret = resource_alloc(work->client, "thread", &handler);
			if (work->ret)
				break;
			work->allocated++;
			work->ret = resource_test_check_data(work->client, handler);
			if (work->ret)
				break;
		}
		break;
	case TEST_GET:
		work->ret = resource_test_check_data(work->client, work->handler);
		break;
	case TEST_RELEASE:
		work->ret = resource_release(work->client, work->handler);
		break;
	case TEST_UNREGISTER:
		work->ret = unregister_client(work->client);
		break;
	}

	kthread_complete_and_exit(&work->done, 0);
}

static void test_run_workers(struct kunit *test, struct resource_test_worker *workers,
			     unsigned int count)
{
	DECLARE_COMPLETION_ONSTACK(ready);
	DECLARE_COMPLETION_ONSTACK(start);
	unsigned int started;

	for (started = 0; started < count; started++) {
		struct resource_test_worker *work = &workers[started];

		work->manager = test_manager(test);
		work->ready = &ready;
		work->start = &start;
		init_completion(&work->done);
		if (IS_ERR(kthread_run(resource_test_thread, work, "resource_test/%u", started)))
			break;
	}

	for (unsigned int i = 0; i < started; i++)
		wait_for_completion(&ready);
	complete_all(&start);
	for (unsigned int i = 0; i < started; i++)
		wait_for_completion(&workers[i].done);

	KUNIT_ASSERT_EQ(test, started, count);
}

static void resource_manager_test_concurrent_register(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct resource_test_worker workers[4] = {};

	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		workers[i].client = kunit_kzalloc(test, sizeof(*workers[i].client), GFP_KERNEL);
		KUNIT_ASSERT_NOT_NULL(test, workers[i].client);
		workers[i].op = TEST_REGISTER;
	}

	test_run_workers(test, workers, ARRAY_SIZE(workers));
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		struct registered_client *client = workers[i].client;

		KUNIT_EXPECT_EQ(test, workers[i].ret, 0);
		KUNIT_EXPECT_PTR_EQ(test, xa_load(&manager->clients, client->client_id), client);
	}

	KUNIT_EXPECT_EQ(test, manager->client_count, ARRAY_SIZE(workers));
}

static void resource_manager_test_concurrent_client_quota(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	struct resource_test_worker workers[4] = {};
	unsigned int allocated = 0;

	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		workers[i].client = client;
		workers[i].op = TEST_ALLOC;
	}

	test_run_workers(test, workers, ARRAY_SIZE(workers));
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		struct resource_test_worker *work = &workers[i];
		bool filled = work->allocated == RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT;

		KUNIT_EXPECT_EQ(test, work->ret, filled ? 0 : -ENOMEM);
		allocated += work->allocated;
	}

	KUNIT_EXPECT_EQ(test, allocated, RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT);
	KUNIT_EXPECT_EQ(test, client->resource_count, allocated);
	KUNIT_EXPECT_EQ(test, client->generation_counter, allocated);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, allocated);
}

static void resource_manager_test_concurrent_manager_quota(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct resource_test_worker workers[CLIENTS_TO_FILL_MANAGER + 1] = {};
	unsigned int allocated = 0;

	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		workers[i].client = test_register_client(test, manager);
		workers[i].op = TEST_ALLOC;
	}

	test_run_workers(test, workers, ARRAY_SIZE(workers));
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		struct resource_test_worker *work = &workers[i];
		bool filled = work->allocated == RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT;

		KUNIT_EXPECT_EQ(test, work->ret, filled ? 0 : -ENOMEM);
		KUNIT_EXPECT_EQ(test, work->client->resource_count, work->allocated);
		allocated += work->allocated;
	}

	KUNIT_EXPECT_EQ(test, allocated, RESOURCE_MANAGER_MAX_OBJECTS);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, allocated);
}

static void resource_manager_test_concurrent_get_release(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);

	for (unsigned int i = 0; i < 16; i++) {
		struct resource_test_worker workers[] = {
			{ .client = client, .op = TEST_GET },
			{ .client = client, .op = TEST_GET },
			{ .client = client, .op = TEST_RELEASE },
			{ .client = client, .op = TEST_RELEASE },
		};
		unsigned int released = 0;
		u64 handler;

		KUNIT_ASSERT_EQ(test, resource_alloc(client, "thread", &handler), 0);
		for (unsigned int j = 0; j < ARRAY_SIZE(workers); j++)
			workers[j].handler = handler;

		test_run_workers(test, workers, ARRAY_SIZE(workers));
		for (unsigned int j = 0; j < ARRAY_SIZE(workers); j++) {
			KUNIT_EXPECT_TRUE(test, !workers[j].ret || workers[j].ret == -ENOENT);
			if (workers[j].op == TEST_RELEASE && !workers[j].ret)
				released++;
		}

		KUNIT_EXPECT_EQ(test, released, 1U);
		KUNIT_EXPECT_TRUE(test, xa_empty(&client->handlers));
		KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
		KUNIT_EXPECT_EQ(test, manager->buffer_count, 0U);
	}
}

static void resource_manager_test_concurrent_unregister(struct kunit *test)
{
	struct resource_manager *manager = test_manager(test);
	struct registered_client *client = test_register_client(test, manager);
	struct resource_test_worker workers[] = {
		{ .client = client, .op = TEST_ALLOC },
		{ .client = client, .op = TEST_GET },
		{ .client = client, .op = TEST_UNREGISTER },
		{ .client = client, .op = TEST_UNREGISTER },
	};
	struct resource_object_buffer *held;
	unsigned int unregistered = 0;
	u64 handler;

	KUNIT_ASSERT_EQ(test, resource_alloc(client, "thread", &handler), 0);
	held = test_get_buffer(test, client, handler);
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++)
		workers[i].handler = handler;

	test_run_workers(test, workers, ARRAY_SIZE(workers));
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		struct resource_test_worker *work = &workers[i];

		if (work->ret == -ENOMEM && work->op == TEST_ALLOC) {
			KUNIT_EXPECT_EQ(test, work->allocated,
					RESOURCE_OBJECT_BUFFER_MAX_PER_CLIENT - 1);
			continue;
		}
		KUNIT_EXPECT_TRUE(test, !work->ret || work->ret == -ENOENT);
		if (work->op == TEST_UNREGISTER && !work->ret)
			unregistered++;
	}

	KUNIT_EXPECT_EQ(test, unregistered, 1U);
	KUNIT_EXPECT_TRUE(test, xa_empty(&client->handlers));
	KUNIT_EXPECT_TRUE(test, xa_empty(&manager->clients));
	KUNIT_EXPECT_EQ(test, client->resource_count, 0U);
	KUNIT_EXPECT_EQ(test, manager->buffer_count, 0U);
	KUNIT_EXPECT_EQ(test, manager->client_count, 0U);
	KUNIT_EXPECT_EQ(test, kref_read(&held->refcount), 1U);
	KUNIT_EXPECT_STREQ(test, held->data, "thread");
}

static struct kunit_case resource_manager_test_cases[] = {
	KUNIT_CASE(resource_manager_test_register),
	KUNIT_CASE(resource_manager_test_alloc_and_get),
	KUNIT_CASE(resource_manager_test_data_sizes),
	KUNIT_CASE(resource_manager_test_release),
	KUNIT_CASE(resource_manager_test_invalid_inputs),
	KUNIT_CASE(resource_manager_test_handle_reuse),
	KUNIT_CASE(resource_manager_test_reference_lifetime),
	KUNIT_CASE(resource_manager_test_unregister_with_buffers),
	KUNIT_CASE(resource_manager_test_isolation),
	KUNIT_CASE(resource_manager_test_client_quota),
	KUNIT_CASE(resource_manager_test_manager_quota),
	KUNIT_CASE(resource_manager_test_concurrent_register),
	KUNIT_CASE(resource_manager_test_concurrent_client_quota),
	KUNIT_CASE(resource_manager_test_concurrent_manager_quota),
	KUNIT_CASE(resource_manager_test_concurrent_get_release),
	KUNIT_CASE(resource_manager_test_concurrent_unregister),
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
