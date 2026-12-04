// SPDX-License-Identifier: GPL-2.0-only

#include <kunit/test.h>
#include "object_registry.h"

static void object_registry_test_all(struct kunit *test)
{
    LIST_HEAD(head);

    // Test insertion
    for (int i = 0; i < 100; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%d", i);
        KUNIT_ASSERT_EQ(test, object_registry_insert(name, &head), 0);
    }

    // Test finding entries
    struct object_registry *entry;
    for (int i = 0; i < 100; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_find(i, &head, &entry), 0);
        KUNIT_ASSERT_EQ(test, entry->id, i);
        char expected_name[20];
        snprintf(expected_name, sizeof(expected_name), "Object_%d", i);
        KUNIT_ASSERT_STREQ(test, entry->name, expected_name);
    }
    entry = NULL;

    // Test counting entries
    u64 count;
    KUNIT_ASSERT_EQ(test, object_registry_count(&head, &count), 0);
    KUNIT_ASSERT_EQ(test, count, 100);

    // Test Remove first 10
    for (int i = 0; i < 10; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_remove(i, &head), 0);
    }
    KUNIT_ASSERT_EQ(test, object_registry_count(&head, &count), 0);
    KUNIT_ASSERT_EQ(test, count, 90);
    // Test Remove middle 10
    for (int i = 40; i < 50; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_remove(i, &head), 0);
    }
    KUNIT_ASSERT_EQ(test, object_registry_count(&head, &count), 0);
    KUNIT_ASSERT_EQ(test, count, 80);
    // Test Remove last 10
    for (int i = 90; i < 100; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_remove(i, &head), 0);
    }
    KUNIT_ASSERT_EQ(test, object_registry_count(&head, &count), 0);
    KUNIT_ASSERT_EQ(test, count, 70);

    // Test finding removed entries
    for (int i = 0; i < 10; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_find(i, &head, &entry), -ENOENT);
    }
    for (int i = 40; i < 50; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_find(i, &head, &entry), -ENOENT);
    }
    for (int i = 90; i < 100; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_find(i, &head, &entry), -ENOENT);
    }
    entry = NULL;

    // Test insert after removal
    for (int i = 90; i < 110; i++) {
        char name[20];
        snprintf(name, sizeof(name), "Object_%d", i);
        KUNIT_ASSERT_EQ(test, object_registry_insert(name, &head), 0);
    }
    
    for (int i = 90; i < 110; i++) {
        KUNIT_ASSERT_EQ(test, object_registry_find(i, &head, &entry), 0);
        KUNIT_ASSERT_EQ(test, entry->id, i);
        char expected_name[20];
        snprintf(expected_name, sizeof(expected_name), "Object_%d", i);
        KUNIT_ASSERT_STREQ(test, entry->name, expected_name);
    }
    entry = NULL;

    KUNIT_ASSERT_EQ(test, object_registry_count(&head, &count), 0);
    KUNIT_ASSERT_EQ(test, count, 90); // 70 remaining

    // Test clearing the registry
    KUNIT_ASSERT_EQ(test, object_registry_clear(&head), 0);
    KUNIT_ASSERT_EQ(test, object_registry_count(&head, &count), 0);
    KUNIT_ASSERT_EQ(test, count, 0);
    KUNIT_ASSERT_NULL(test, entry);
}

static struct kunit_case object_registry_test_cases[] = {
    KUNIT_CASE(object_registry_test_all),
    {}
};

static struct kunit_suite object_registry_test_suite = {
    .name = "object_registry",
    .test_cases = object_registry_test_cases,
};

kunit_test_suite(object_registry_test_suite);

MODULE_LICENSE("GPL");
