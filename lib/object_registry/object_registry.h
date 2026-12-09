/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef _LINUX_OBJECT_REGISTRY_H
#define _LINUX_OBJECT_REGISTRY_H

#include <linux/list.h>
#include <linux/types.h>
#include <linux/mutex.h>
#include <linux/kref.h>

/**
 * struct registry_manager - Owns the list of registered objects
 * @head: List of registered objects, protected by @lock.
 * @lock: Mutex acquired and released internally by the registry operations.
 *
 * The caller owns the manager storage and must initialize it before use.
 * Do not hold @lock when calling an operation that takes it. Direct list
 * traversal requires holding @lock or excluding concurrent registry users.
 *
 * Before freeing the manager, prevent new operations, wait for in-flight
 * operations to finish, and clear the registry. An entry reference does not
 * pin the manager. An entry can outlive the manager once it is unlinked.
 */
struct registry_manager {
	struct list_head head;
	struct mutex lock;
};

/**
 * struct object_registry - A reference-counted registry entry
 * @id: Identifier, immutable after insertion.
 * @name: NUL-terminated name copied on insertion and owned by the entry.
 *        Its contents are immutable after insertion.
 * @node: List linkage managed by the registry under the manager mutex.
 *        Callers must not modify it.
 * @refcount: One reference for registry membership plus any caller references.
 *
 * A caller holding a reference may read @id and @name without the manager
 * mutex. The name is valid for the lifetime of that reference.
 * object_registry_find() returns an owned reference on success. A caller
 * may take another reference with kref_get() while already holding a valid
 * reference, and must release each owned reference with kref_put(), using
 * object_registry_release() as the callback.
 */
struct object_registry {
	u64 id;
	char const *name;

	struct list_head node;
	struct kref refcount;
};

void init_registry_manager(struct registry_manager *mgr);
int object_registry_insert(u64 id, char const *name, struct registry_manager *mgr);
int object_registry_find(u64 id, struct registry_manager *mgr, struct object_registry **out);
void object_registry_release(struct kref *ref);
int object_registry_remove(u64 id, struct registry_manager *mgr);
int object_registry_count(struct registry_manager *mgr, u64 *out_count);
int object_registry_clear(struct registry_manager *mgr);

#endif
