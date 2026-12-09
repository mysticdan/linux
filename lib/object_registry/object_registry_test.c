// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include <linux/completion.h>
#include <linux/kthread.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/refcount.h>
#include <linux/string.h>

#include "object_registry.h"

static int object_registry_init(struct kunit *test)
{
	struct registry_manager *mgr = kzalloc(sizeof(struct registry_manager), GFP_KERNEL);

	if (!mgr)
		return -ENOMEM;

	init_registry_manager(mgr);
	test->priv = mgr;

	return 0;
}

static void object_registry_exit(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	object_registry_clear(mgr);

	kfree(mgr);
}

static void object_registry_test_insert_and_find(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	for (u64 i = 0; i < 100; i++) {
		struct object_registry *entry;
		int ret = object_registry_find(i, mgr, &entry);

		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_ASSERT_NOT_NULL(test, entry);
		KUNIT_EXPECT_EQ(test, kref_read(&entry->refcount), 2U);
		KUNIT_EXPECT_EQ(test, entry->id, i);
		char expected_name[20];

		snprintf(expected_name, sizeof(expected_name), "Object_%llu", i);
		KUNIT_EXPECT_STREQ(test, entry->name, expected_name);
		kref_put(&entry->refcount, object_registry_release);
	}

	// Test finding a non-existent entry
	struct object_registry *entry;
	int ret = object_registry_find(200, mgr, &entry);

	KUNIT_ASSERT_EQ(test, ret, -ENOENT);
}

static void object_registry_test_insert_duplicate(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "New_Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, -EEXIST);
	}

	for (u64 i = 0; i < 100; i++) {
		struct object_registry *entry;
		int ret = object_registry_find(i, mgr, &entry);

		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_ASSERT_NOT_NULL(test, entry);
		KUNIT_EXPECT_EQ(test, entry->id, i);
		char expected_name[20];

		snprintf(expected_name, sizeof(expected_name), "Object_%llu", i);
		KUNIT_EXPECT_STREQ(test, entry->name, expected_name);
		kref_put(&entry->refcount, object_registry_release);
	}

	u64 count;
	int ret = object_registry_count(mgr, &count);

	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, count, 100);
}

static void object_registry_test_remove(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	// Remove First 10 entries
	for (u64 i = 0; i < 10; i++) {
		int ret = object_registry_remove(i, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	// Remove Middle 10 entries
	for (u64 i = 45; i < 55; i++) {
		int ret = object_registry_remove(i, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	// Remove Last 10 entries
	for (u64 i = 90; i < 100; i++) {
		int ret = object_registry_remove(i, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	// Verify that removed entries are no longer found
	for (u64 i = 0; i < 10; i++) {
		struct object_registry *entry;
		int ret = object_registry_find(i, mgr, &entry);

		KUNIT_ASSERT_EQ(test, ret, -ENOENT);
	}

	for (u64 i = 45; i < 55; i++) {
		struct object_registry *entry;
		int ret = object_registry_find(i, mgr, &entry);

		KUNIT_ASSERT_EQ(test, ret, -ENOENT);
	}

	for (u64 i = 90; i < 100; i++) {
		struct object_registry *entry;
		int ret = object_registry_find(i, mgr, &entry);

		KUNIT_ASSERT_EQ(test, ret, -ENOENT);
	}

	// Remove non-existent entry
	for (u64 i = 200; i < 210; i++) {
		int ret = object_registry_remove(i, mgr);

		KUNIT_ASSERT_EQ(test, ret, -ENOENT);
	}
}

static void object_registry_test_count(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	u64 count;
	int ret = object_registry_count(mgr, &count);

	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, count, 100);

	// Remove an entry and check the count again
	for (u64 i = 0; i < 10; i++) {
		int ret = object_registry_remove(i, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	ret = object_registry_count(mgr, &count);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, count, 90);
}

static void object_registry_test_iteration(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	u64 expected_id = 0;
	struct object_registry *entry;

	list_for_each_entry(entry, &mgr->head, node) {
		KUNIT_ASSERT_EQ(test, entry->id, expected_id);
		char expected_name[20];

		snprintf(expected_name, sizeof(expected_name), "Object_%llu", expected_id);
		KUNIT_ASSERT_STREQ(test, entry->name, expected_name);
		expected_id++;
	}

	KUNIT_ASSERT_EQ(test, expected_id, 100);
}

static void object_registry_test_clear(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	u64 count;
	int ret = object_registry_count(mgr, &count);

	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, count, 100);

	ret = object_registry_clear(mgr);
	KUNIT_ASSERT_EQ(test, ret, 0);

	ret = object_registry_count(mgr, &count);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, count, 0);
}

static void object_registry_test_id_reuse(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	for (u64 i = 0; i < 100; i++) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	for (u64 i = 0; i < 10; i++) {
		int ret = object_registry_remove(i, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	for (u64 i = 0; i < 10; i++) {
		char name[20];

		snprintf(name, sizeof(name), "New_Object_%llu", i);
		int ret = object_registry_insert(i, name, mgr);

		KUNIT_ASSERT_EQ(test, ret, 0);
	}

	for (u64 i = 0; i < 10; i++) {
		struct object_registry *entry;
		int ret = object_registry_find(i, mgr, &entry);

		KUNIT_ASSERT_EQ(test, ret, 0);
		KUNIT_ASSERT_NOT_NULL(test, entry);
		KUNIT_EXPECT_EQ(test, entry->id, i);
		char expected_name[20];

		snprintf(expected_name, sizeof(expected_name), "New_Object_%llu", i);
		KUNIT_EXPECT_STREQ(test, entry->name, expected_name);
		kref_put(&entry->refcount, object_registry_release);
	}
}

static void object_registry_test_invalid_inputs(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;

	// Test inserting with NULL manager
	int ret = object_registry_insert(1, "Object_1", NULL);

	KUNIT_ASSERT_EQ(test, ret, -EINVAL);

	// Test inserting with NULL name
	ret = object_registry_insert(1, NULL, mgr);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);

	// Test inserting with empty name
	ret = object_registry_insert(1, "", mgr);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);

	// Test finding with NULL manager
	struct object_registry *entry = NULL;

	ret = object_registry_find(1, NULL, &entry);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);
	KUNIT_ASSERT_NULL(test, entry);

	// Test finding with NULL out pointer
	ret = object_registry_find(1, mgr, NULL);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);
	KUNIT_ASSERT_NULL(test, entry);

	// Test findings in empty list
	ret = object_registry_find(1, mgr, &entry);
	KUNIT_ASSERT_EQ(test, ret, -ENOENT);
	KUNIT_ASSERT_NULL(test, entry);

	// Test removing with NULL manager
	ret = object_registry_remove(1, NULL);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);

	// Test remove in empty list
	ret = object_registry_remove(1, mgr);
	KUNIT_ASSERT_EQ(test, ret, -ENOENT);

	// Test counting with NULL manager
	u64 count;

	ret = object_registry_count(NULL, &count);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);

	// Test counting with NULL out_count pointer
	ret = object_registry_count(mgr, NULL);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);

	// Test counting in empty list
	ret = object_registry_count(mgr, &count);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_ASSERT_EQ(test, count, 0);

	// Test clearing with NULL manager
	ret = object_registry_clear(NULL);
	KUNIT_ASSERT_EQ(test, ret, -EINVAL);
}

static void object_registry_test_allocation_failure(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;
	u64 count;
	int ret;

	current->fail_nth = 1; // Fail kzalloc()
	ret = object_registry_insert(1, "Object_1", mgr);
	current->fail_nth = 0;
	KUNIT_ASSERT_EQ(test, ret, -ENOMEM);

	// With Kmemleak enabled, its metadata allocation follows kzalloc().
	current->fail_nth = 3; // Fail kstrdup()
	ret = object_registry_insert(1, "Object_1", mgr);
	current->fail_nth = 0;
	KUNIT_ASSERT_EQ(test, ret, -ENOMEM);

	ret = object_registry_count(mgr, &count);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, count, 0);
}

struct object_registry_thread_data {
	struct registry_manager *mgr;
	struct completion start;
	struct completion done;
};

static int object_registry_thread(void *data)
{
	struct object_registry_thread_data *work = data;
	int ret;

	wait_for_completion(&work->start);

	int count = 0;
	int i = 0;

	while (count < 100 && i < 400) {
		char name[20];

		snprintf(name, sizeof(name), "Object_%d", i);
		ret = object_registry_insert(i, name, work->mgr);
		if (ret == 0) {
			count++;
		} else if (ret && ret != -EEXIST) {
			pr_err("object_registry_insert failed: ret=%d\n", ret);
			kthread_complete_and_exit(&work->done, ret);
		}

		struct object_registry *entry = NULL;

		ret = object_registry_find(i, work->mgr, &entry);
		if (ret == 0 && entry != NULL) {
			kref_put(&entry->refcount, object_registry_release);
		} else if (ret == 0) {
			pr_err("object_registry_find returned NULL entry for Object_%d\n", i);
			kthread_complete_and_exit(&work->done, -EINVAL);
		} else if (entry != NULL) {
			pr_err("object_registry_find returned entry for Object_%d but ret=%d\n", i, ret);
			kref_put(&entry->refcount, object_registry_release);
			kthread_complete_and_exit(&work->done, -EINVAL);
		} else {
			pr_err("object_registry_find failed for Object_%d: ret=%d\n", i, ret);
			kthread_complete_and_exit(&work->done, ret);
		}
		i++;
	}

	kthread_complete_and_exit(&work->done, ret);
}

static void object_registry_test_concurrent_insert_and_find(struct kunit *test)
{
	struct object_registry_thread_data work = { .mgr = test->priv };
	struct task_struct *threads[4];
	unsigned int started;
	u64 count;
	int ret;

	init_completion(&work.start);
	init_completion(&work.done);

	for (started = 0; started < ARRAY_SIZE(threads); started++) {
		threads[started] = kthread_create(object_registry_thread, &work, "object_registry/%u", started);
		if (IS_ERR(threads[started]))
			break;
		get_task_struct(threads[started]);
		wake_up_process(threads[started]);
	}

	complete_all(&work.start);
	for (unsigned int i = 0; i < started; i++)
		wait_for_completion(&work.done);
	for (unsigned int i = 0; i < started; i++) {
		ret = kthread_stop_put(threads[i]);
		KUNIT_EXPECT_EQ(test, ret, 0);
	}

	KUNIT_ASSERT_EQ(test, started, ARRAY_SIZE(threads));
	ret = object_registry_count(work.mgr, &count);
	KUNIT_ASSERT_EQ(test, ret, 0);
	KUNIT_EXPECT_EQ(test, count, 400);
}

enum {
	REMOVE_THREADS = 4,
	REMOVE_ENTRIES_PER_THREAD = 25,
	REMOVE_ENTRIES = REMOVE_THREADS * REMOVE_ENTRIES_PER_THREAD,
};

struct object_registry_remove_data {
	struct registry_manager *mgr;
	struct completion *start;
	struct completion done;
	u64 first_id;
	int ret;
};

static int object_registry_remove_thread(void *data)
{
	struct object_registry_remove_data *work = data;

	wait_for_completion(work->start);

	for (u64 i = work->first_id; i < work->first_id + REMOVE_ENTRIES_PER_THREAD; i++) {
		work->ret = object_registry_remove(i, work->mgr);
		if (work->ret)
			break;
	}

	kthread_complete_and_exit(&work->done, 0);
}

static void object_registry_test_find_during_remove(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;
	struct object_registry_remove_data workers[REMOVE_THREADS];
	struct object_registry **entries;
	DECLARE_COMPLETION_ONSTACK(start);
	unsigned int held = 0;
	unsigned int started;
	int ret;

	entries = kunit_kcalloc(test, REMOVE_ENTRIES, sizeof(*entries), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, entries);

	for (u64 i = 0; i < REMOVE_ENTRIES; i++) {
		struct object_registry *entry = NULL;
		char name[20];

		snprintf(name, sizeof(name), "Object_%llu", i);
		ret = object_registry_insert(i, name, mgr);
		KUNIT_EXPECT_EQ(test, ret, 0);
		if (ret)
			goto put_entries;

		ret = object_registry_find(i, mgr, &entry);
		KUNIT_EXPECT_EQ(test, ret, 0);
		KUNIT_EXPECT_NOT_NULL(test, entry);
		if (ret || !entry)
			goto put_entries;
		entries[held++] = entry;
	}

	for (started = 0; started < ARRAY_SIZE(workers); started++) {
		struct object_registry_remove_data *work = &workers[started];
		struct task_struct *thread;

		work->mgr = mgr;
		work->start = &start;
		work->first_id = started * REMOVE_ENTRIES_PER_THREAD;
		init_completion(&work->done);
		thread = kthread_run(object_registry_remove_thread, work, "object_registry/remove%u", started);
		if (IS_ERR(thread))
			break;
	}

	complete_all(&start);
	ret = 0;
	for (unsigned int i = 0; i < started; i++) {
		wait_for_completion(&workers[i].done);
		KUNIT_EXPECT_EQ_MSG(test, workers[i].ret, 0, "remove worker %u", i);
		if (workers[i].ret)
			ret = workers[i].ret;
	}
	KUNIT_EXPECT_EQ(test, started, ARRAY_SIZE(workers));
	if (ret || started != ARRAY_SIZE(workers))
		goto put_entries;

	for (u64 i = 0; i < REMOVE_ENTRIES; i++) {
		struct object_registry *entry = entries[i];
		struct object_registry *found = NULL;
		char name[20];

		ret = object_registry_find(i, mgr, &found);
		KUNIT_EXPECT_EQ(test, ret, -ENOENT);
		KUNIT_EXPECT_NULL(test, found);
		if (!ret && found)
			kref_put(&found->refcount, object_registry_release);

		snprintf(name, sizeof(name), "Object_%llu", i);
		KUNIT_EXPECT_EQ(test, kref_read(&entry->refcount), 1U);
		KUNIT_EXPECT_EQ(test, entry->id, i);
		KUNIT_EXPECT_STREQ(test, entry->name, name);
	}

put_entries:
	for (unsigned int i = 0; i < held; i++)
		kref_put(&entries[i]->refcount, object_registry_release);
}

static int object_registry_check_name(struct registry_manager *mgr, u64 id, const char *name)
{
	struct object_registry *entry = NULL;
	int ret;

	ret = object_registry_find(id, mgr, &entry);
	if (ret)
		return entry ? -EINVAL : ret;
	if (!entry)
		return -EINVAL;

	if (entry->id != id || !entry->name || strcmp(entry->name, name))
		ret = -EINVAL;
	kref_put(&entry->refcount, object_registry_release);
	return ret;
}

static void object_registry_test_isolation(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;
	struct registry_manager other;

	init_registry_manager(&other);
	KUNIT_ASSERT_EQ(test, object_registry_insert(1, "First", mgr), 0);
	KUNIT_EXPECT_EQ(test, object_registry_insert(1, "Second", &other), 0);

	KUNIT_EXPECT_EQ(test, object_registry_check_name(mgr, 1, "First"), 0);
	KUNIT_EXPECT_EQ(test, object_registry_check_name(&other, 1, "Second"), 0);

	KUNIT_EXPECT_EQ(test, object_registry_remove(1, mgr), 0);
	KUNIT_EXPECT_EQ(test, object_registry_check_name(mgr, 1, "First"), -ENOENT);
	KUNIT_EXPECT_EQ(test, object_registry_check_name(&other, 1, "Second"), 0);
	KUNIT_EXPECT_EQ(test, object_registry_clear(&other), 0);
	KUNIT_EXPECT_EQ(test, object_registry_check_name(&other, 1, "Second"), -ENOENT);
}

enum object_registry_worker_op {
	REGISTRY_INSERT,
	REGISTRY_LOOKUP,
	REGISTRY_REMOVE,
	REGISTRY_CLEAR,
};

struct object_registry_worker {
	struct registry_manager *mgr;
	struct completion *start;
	struct completion done;
	enum object_registry_worker_op op;
	u64 id;
	const char *name;
	int ret;
};

static int object_registry_worker_fn(void *data)
{
	struct object_registry_worker *work = data;

	wait_for_completion(work->start);

	switch (work->op) {
	case REGISTRY_INSERT:
		work->ret = object_registry_insert(work->id, work->name, work->mgr);
		break;
	case REGISTRY_LOOKUP:
		work->ret = object_registry_check_name(work->mgr, work->id, work->name);
		break;
	case REGISTRY_REMOVE:
		work->ret = object_registry_remove(work->id, work->mgr);
		break;
	case REGISTRY_CLEAR:
		work->ret = object_registry_clear(work->mgr);
		break;
	default:
		work->ret = -EINVAL;
		break;
	}

	kthread_complete_and_exit(&work->done, 0);
}

static unsigned int object_registry_run_workers(struct registry_manager *mgr, struct object_registry_worker *workers, unsigned int count)
{
	DECLARE_COMPLETION_ONSTACK(start);
	unsigned int started;

	for (started = 0; started < count; started++) {
		struct object_registry_worker *work = &workers[started];

		work->mgr = mgr;
		work->start = &start;
		init_completion(&work->done);
		if (IS_ERR(kthread_run(object_registry_worker_fn, work, "registry_op/%u", started)))
			break;
	}

	complete_all(&start);
	for (unsigned int i = 0; i < started; i++)
		wait_for_completion(&workers[i].done);

	return started;
}

static void object_registry_test_concurrent_insert(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;
	struct object_registry_worker workers[] = {
		{ .op = REGISTRY_INSERT, .id = 0, .name = "First" },
		{ .op = REGISTRY_INSERT, .id = 1, .name = "Second" },
		{ .op = REGISTRY_INSERT, .id = 2, .name = "Third" },
		{ .op = REGISTRY_INSERT, .id = 3, .name = "Fourth" },
	};
	unsigned int inserted = 0;
	u64 count;

	KUNIT_ASSERT_EQ(test, object_registry_run_workers(mgr, workers, ARRAY_SIZE(workers)), ARRAY_SIZE(workers));
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		KUNIT_EXPECT_EQ(test, workers[i].ret, 0);
		KUNIT_EXPECT_EQ(test, object_registry_check_name(mgr, i, workers[i].name), 0);
		workers[i].id = ARRAY_SIZE(workers);
	}

	KUNIT_ASSERT_EQ(test, object_registry_run_workers(mgr, workers, ARRAY_SIZE(workers)), ARRAY_SIZE(workers));
	for (unsigned int i = 0; i < ARRAY_SIZE(workers); i++) {
		if (workers[i].ret) {
			KUNIT_EXPECT_EQ(test, workers[i].ret, -EEXIST);
			continue;
		}
		inserted++;
		KUNIT_EXPECT_EQ(test, object_registry_check_name(mgr, workers[i].id, workers[i].name), 0);
	}
	KUNIT_EXPECT_EQ(test, inserted, 1U);
	KUNIT_ASSERT_EQ(test, object_registry_count(mgr, &count), 0);
	KUNIT_EXPECT_EQ(test, count, ARRAY_SIZE(workers) + 1);
}

static void object_registry_test_concurrent_remove_same_id(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;
	struct object_registry_worker workers[] = {
		{ .op = REGISTRY_LOOKUP, .id = 1, .name = "Object_1" },
		{ .op = REGISTRY_REMOVE, .id = 1 },
		{ .op = REGISTRY_REMOVE, .id = 1 },
		{ .op = REGISTRY_REMOVE, .id = 1 },
		{ .op = REGISTRY_REMOVE, .id = 1 },
	};
	unsigned int removed = 0;
	u64 count;

	KUNIT_ASSERT_EQ(test, object_registry_insert(1, "Object_1", mgr), 0);
	KUNIT_ASSERT_EQ(test, object_registry_run_workers(mgr, workers, ARRAY_SIZE(workers)), ARRAY_SIZE(workers));

	/* The lookup may acquire a reference before the winning remove. */
	KUNIT_EXPECT_TRUE(test, workers[0].ret == 0 || workers[0].ret == -ENOENT);
	for (unsigned int i = 1; i < ARRAY_SIZE(workers); i++) {
		if (!workers[i].ret)
			removed++;
		else
			KUNIT_EXPECT_EQ(test, workers[i].ret, -ENOENT);
	}
	KUNIT_EXPECT_EQ(test, removed, 1U);
	KUNIT_ASSERT_EQ(test, object_registry_count(mgr, &count), 0);
	KUNIT_EXPECT_EQ(test, count, 0);
}

static void object_registry_test_concurrent_clear(struct kunit *test)
{
	struct registry_manager *mgr = test->priv;
	struct object_registry_worker workers[] = {
		{ .op = REGISTRY_LOOKUP, .id = 0, .name = "Old" },
		{ .op = REGISTRY_INSERT, .id = 100, .name = "New" },
		{ .op = REGISTRY_CLEAR },
		{ .op = REGISTRY_CLEAR },
		{ .op = REGISTRY_CLEAR },
	};
	u64 count;
	int ret;

	for (u64 i = 0; i < 100; i++)
		KUNIT_ASSERT_EQ(test, object_registry_insert(i, "Old", mgr), 0);

	KUNIT_ASSERT_EQ(test, object_registry_run_workers(mgr, workers, ARRAY_SIZE(workers)), ARRAY_SIZE(workers));
	KUNIT_EXPECT_TRUE(test, workers[0].ret == 0 || workers[0].ret == -ENOENT);
	for (unsigned int i = 1; i < ARRAY_SIZE(workers); i++)
		KUNIT_EXPECT_EQ_MSG(test, workers[i].ret, 0, "worker %u", i);

	/* Only the new entry may remain, if inserted after the last clear. */
	ret = object_registry_check_name(mgr, 100, "New");
	KUNIT_EXPECT_TRUE(test, ret == 0 || ret == -ENOENT);
	KUNIT_ASSERT_EQ(test, object_registry_count(mgr, &count), 0);
	KUNIT_EXPECT_EQ(test, count, ret == 0 ? 1 : 0);
}

static struct kunit_case object_registry_test_cases[] = {
	KUNIT_CASE(object_registry_test_insert_and_find),
	KUNIT_CASE(object_registry_test_insert_duplicate),
	KUNIT_CASE(object_registry_test_remove),
	KUNIT_CASE(object_registry_test_count),
	KUNIT_CASE(object_registry_test_iteration),
	KUNIT_CASE(object_registry_test_clear),
	KUNIT_CASE(object_registry_test_id_reuse),
	KUNIT_CASE(object_registry_test_invalid_inputs),
	KUNIT_CASE(object_registry_test_allocation_failure),
	KUNIT_CASE(object_registry_test_concurrent_insert_and_find),
	KUNIT_CASE(object_registry_test_find_during_remove),
	KUNIT_CASE(object_registry_test_isolation),
	KUNIT_CASE(object_registry_test_concurrent_insert),
	KUNIT_CASE(object_registry_test_concurrent_remove_same_id),
	KUNIT_CASE(object_registry_test_concurrent_clear),
	{}
};

static struct kunit_suite object_registry_test_suite = {
	.name = "object_registry",
	.init = object_registry_init,
	.exit = object_registry_exit,
	.test_cases = object_registry_test_cases,
};

kunit_test_suite(object_registry_test_suite);

MODULE_LICENSE("GPL");
