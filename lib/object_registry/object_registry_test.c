// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include "object_registry.h"
#include <linux/sched.h>

static int object_registry_init(struct kunit *test)
{
    struct list_head *head = kzalloc(sizeof(struct list_head), GFP_KERNEL);
    if (!head)
        return -ENOMEM;

    INIT_LIST_HEAD(head);

    test->priv = head;

    return 0;
}

static void object_registry_exit(struct kunit *test)
{
    struct list_head *head = test->priv;

    object_registry_clear(head);

    kfree(head);
}

static void object_registry_test_insert_and_find(struct kunit *test)
{
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    for (u64 i = 0; i < 100; i++) {
        struct object_registry *entry;
        int ret = object_registry_find(i, head, &entry);
        KUNIT_ASSERT_EQ(test, ret, 0);
        KUNIT_ASSERT_NOT_NULL(test, entry);
        KUNIT_ASSERT_EQ(test, entry->id, i);
        char expected_name[20];
        snprintf(expected_name, sizeof(expected_name), "Object_%llu", i);
        KUNIT_ASSERT_STREQ(test, entry->name, expected_name);
    }

    // Test finding a non-existent entry
    struct object_registry *entry;
    int ret = object_registry_find(200, head, &entry);
    KUNIT_ASSERT_EQ(test, ret, -ENOENT);
}

static void object_registry_test_insert_duplicate(struct kunit *test)
{
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "New_Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, -EEXIST);
    }

    for (u64 i = 0; i < 100; i++) {
        struct object_registry *entry;
        int ret = object_registry_find(i, head, &entry);
        KUNIT_ASSERT_EQ(test, ret, 0);
        KUNIT_ASSERT_NOT_NULL(test, entry);
        KUNIT_ASSERT_EQ(test, entry->id, i);
        char expected_name[20];
        snprintf(expected_name, sizeof(expected_name), "Object_%llu", i);
        KUNIT_ASSERT_STREQ(test, entry->name, expected_name);
    }

    u64 count;
    int ret = object_registry_count(head, &count);
    KUNIT_ASSERT_EQ(test, ret, 0);
    KUNIT_ASSERT_EQ(test, count, 100);
}

static void object_registry_test_remove(struct kunit *test)
{
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    // Remove First 10 entries
    for (u64 i = 0; i < 10; i++) {
        int ret = object_registry_remove(i, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    // Remove Middle 10 entries
    for (u64 i = 45; i < 55; i++) {
        int ret = object_registry_remove(i, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    // Remove Last 10 entries
    for (u64 i = 90; i < 100; i++) {
        int ret = object_registry_remove(i, head);
        KUNIT_ASSERT_EQ(test, ret, 0);      
    }

    // Verify that removed entries are no longer found
    for (u64 i = 0; i < 10; i++) {
        struct object_registry *entry;
        int ret = object_registry_find(i, head, &entry);
        KUNIT_ASSERT_EQ(test, ret, -ENOENT);
    }

    for (u64 i = 45; i < 55; i++) {
        struct object_registry *entry;
        int ret = object_registry_find(i, head, &entry);
        KUNIT_ASSERT_EQ(test, ret, -ENOENT);
    }

    for (u64 i = 90; i < 100; i++) {
        struct object_registry *entry;
        int ret = object_registry_find(i, head, &entry);
        KUNIT_ASSERT_EQ(test, ret, -ENOENT);
    }

    // Remove non-existent entry
    for (u64 i = 200; i < 210; i++) {
        int ret = object_registry_remove(i, head);
        KUNIT_ASSERT_EQ(test, ret, -ENOENT);
    }
}

static void object_registry_test_count(struct kunit *test)
{
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    u64 count;
    int ret = object_registry_count(head, &count);
    KUNIT_ASSERT_EQ(test, ret, 0);
    KUNIT_ASSERT_EQ(test, count, 100);

    // Remove an entry and check the count again
    for (u64 i = 0; i < 10; i++) {
        int ret = object_registry_remove(i, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    ret = object_registry_count(head, &count);
    KUNIT_ASSERT_EQ(test, ret, 0);
    KUNIT_ASSERT_EQ(test, count, 90);
}

static void object_registry_test_iteration(struct kunit *test)
{
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    u64 expected_id = 0;
    struct object_registry *entry;
    list_for_each_entry(entry, head, node) {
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
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    u64 count;
    int ret = object_registry_count(head, &count);
    KUNIT_ASSERT_EQ(test, ret, 0);
    KUNIT_ASSERT_EQ(test, count, 100);

    ret = object_registry_clear(head);
    KUNIT_ASSERT_EQ(test, ret, 0);

    ret = object_registry_count(head, &count);
    KUNIT_ASSERT_EQ(test, ret, 0);
    KUNIT_ASSERT_EQ(test, count, 0);
}

static void object_registry_test_id_reuse(struct kunit *test)
{
    struct list_head *head = test->priv;

    for (u64 i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    for (u64 i = 0; i < 10; i++) {
        int ret = object_registry_remove(i, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    for (u64 i = 0; i < 10; i++) {
        char name[20];
        snprintf(name, sizeof(name), "New_Object_%llu", i);
        int ret = object_registry_insert(i, name, head);
        KUNIT_ASSERT_EQ(test, ret, 0);
    }

    for (u64 i = 0; i < 10; i++) {
        struct object_registry *entry;
        int ret = object_registry_find(i, head, &entry);
        KUNIT_ASSERT_EQ(test, ret, 0);
        KUNIT_ASSERT_NOT_NULL(test, entry);
        KUNIT_ASSERT_EQ(test, entry->id, i);
        char expected_name[20];
        snprintf(expected_name, sizeof(expected_name), "New_Object_%llu", i);
        KUNIT_ASSERT_STREQ(test, entry->name, expected_name);
    }
}

static void object_registry_test_invalid_inputs(struct kunit *test)
{
    struct list_head *head = test->priv;

    // Test inserting with NULL head
    int ret = object_registry_insert(1, "Object_1", NULL);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test inserting with NULL name
    ret = object_registry_insert(1, NULL, head);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test inserting with empty name
    ret = object_registry_insert(1, "", head);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test finding with NULL head
    struct object_registry *entry;
    ret = object_registry_find(1, NULL, &entry);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test finding with NULL out pointer
    ret = object_registry_find(1, head, NULL);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test findings in empty list
    ret = object_registry_find(1, head, &entry);
    KUNIT_ASSERT_EQ(test, ret, -ENOENT);

    // Test removing with NULL head
    ret = object_registry_remove(1, NULL);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test remove in empty list
    ret = object_registry_remove(1, head);
    KUNIT_ASSERT_EQ(test, ret, -ENOENT);

    // Test counting with NULL head
    u64 count;
    ret = object_registry_count(NULL, &count);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test counting with NULL out_count pointer
    ret = object_registry_count(head, NULL);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);

    // Test counting in empty list
    ret = object_registry_count(head, &count);
    KUNIT_ASSERT_EQ(test, ret, 0);
    KUNIT_ASSERT_EQ(test, count, 0);

    // Test clearing with NULL head
    ret = object_registry_clear(NULL);
    KUNIT_ASSERT_EQ(test, ret, -EINVAL);
}

static void object_registry_test_allocation_failure(struct kunit *test)
{
    struct list_head *head = test->priv;

    current->fail_nth = 1; // Fail the first allocation
    int ret = object_registry_insert(1, "Object_1", head);
    KUNIT_ASSERT_EQ(test, ret, -ENOMEM);
    current->fail_nth = 0; // Reset allocation failure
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
