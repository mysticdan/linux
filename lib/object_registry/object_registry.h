/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef _LINUX_OBJECT_REGISTRY_H
#define _LINUX_OBJECT_REGISTRY_H

#include <linux/list.h>
#include <linux/types.h>
#include <linux/mutex.h>
#include <linux/kref.h>

struct registry_manager {
    struct list_head head;
    struct mutex lock;
};

struct object_registry {
    u64 id;
    char const *name;

    struct list_head node;
    struct kref refcount;
};

int object_registry_insert(u64 id, char const *name, struct registry_manager *mgr);
int object_registry_find(u64 id, struct registry_manager *mgr, struct object_registry **out);
void object_registry_release(struct kref *ref);
int object_registry_remove(u64 id, struct registry_manager *mgr);
int object_registry_count(struct registry_manager *mgr, u64 *out_count);
int object_registry_clear(struct registry_manager *mgr);

#endif