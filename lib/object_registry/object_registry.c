// SPDX-License-Identifier: GPL-2.0-only

#include "object_registry.h"
#include <linux/slab.h>
#include <linux/errno.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/container_of.h>

/**
 * init_registry_manager() - Initialize an empty registry manager
 * @mgr: Valid, writable storage for a manager that is not in use.
 *
 * Initializes the list and mutex. Call this before publishing @mgr to other
 * users. Do not reinitialize a manager that has registered entries or pending
 * operations.
 *
 * Context: Does not sleep. The caller must have exclusive access to @mgr.
 */
void init_registry_manager(struct registry_manager *mgr)
{
	INIT_LIST_HEAD(&mgr->head);
	mutex_init(&mgr->lock);
}

/**
 * object_registry_insert() - Add a new entry to the registry
 * @id: Identifier, unique among currently registered entries on success.
 * @name: Nonempty, NUL-terminated string, stable and valid during the call.
 * @mgr: Initialized registry manager.
 *
 * The registry copies @name, so the caller keeps ownership of the input
 * string. On success, the registry owns the entry's initial reference.
 * No reference is returned to the caller. On failure, no entry is added.
 *
 * The entry and its name are allocated before the duplicate ID check.
 * Allocation failure returns %-ENOMEM even if @id is already registered.
 *
 * Context: Process context. May sleep. Takes and releases the manager mutex.
 * Return: %0 on success, %-EINVAL for a %NULL manager or a %NULL or empty
 * name, %-EEXIST if a duplicate ID is detected, or %-ENOMEM on allocation
 * failure.
 */
int object_registry_insert(u64 id, char const *name, struct registry_manager *mgr)
{
	if (!mgr || !name) {
		pr_err("registry_manager or name is NULL: mgr=%p, name=%p\n", mgr, name);
		return -EINVAL;
	}
	if (name[0] == '\0') {
		pr_err("name is empty string\n");
		return -EINVAL;
	}

	struct object_registry *entry;

	entry = kzalloc_obj(struct object_registry, GFP_KERNEL);
	if (!entry) {
		pr_err("Failed to allocate memory for object_registry entry\n");
		return -ENOMEM;
	}
	entry->id = id;
	entry->name = kstrdup(name, GFP_KERNEL);
	if (!entry->name) {
		pr_err("Failed to allocate memory for name string\n");
		kfree(entry);
		return -ENOMEM;
	}
	INIT_LIST_HEAD(&entry->node);
	kref_init(&entry->refcount);

	mutex_lock(&mgr->lock);
	struct object_registry *existing_entry;

	list_for_each_entry(existing_entry, &mgr->head, node) {
		if (existing_entry->id == id) {
			mutex_unlock(&mgr->lock);
			kfree(entry->name);
			kfree(entry);
			return -EEXIST;
		}
	}
	list_add_tail(&entry->node, &mgr->head);
	mutex_unlock(&mgr->lock);

	return 0;
}

/**
 * object_registry_find() - Look up an entry and acquire a reference
 * @id: Identifier to look up.
 * @mgr: Initialized registry manager.
 * @out: Writable location for the result pointer.
 *
 * On success, the caller owns one reference to the returned entry. The
 * reference is acquired under the manager mutex and keeps the entry and its
 * name alive even if the entry is subsequently removed. After the last use,
 * the caller must call ``kref_put(&entry->refcount, object_registry_release)``
 * for the returned entry.
 *
 * The output is set to %NULL on %-ENOENT and is left unchanged on %-EINVAL.
 *
 * Context: Process context. May sleep. Takes and releases the manager mutex.
 * Return: %0 on success, %-ENOENT if @id is not registered, or %-EINVAL
 * if @mgr or @out is %NULL.
 */
int object_registry_find(u64 id, struct registry_manager *mgr, struct object_registry **out)
{
	if (!mgr || !out) {
		pr_err("registry_manager or out is NULL: mgr=%p, out=%p\n", mgr, out);
		return -EINVAL;
	}

	struct object_registry *entry;

	mutex_lock(&mgr->lock);
	list_for_each_entry(entry, &mgr->head, node) {
		if (entry->id == id) {
			kref_get(&entry->refcount);
			*out = entry;
			mutex_unlock(&mgr->lock);
			return 0;
		}
	}

	*out = NULL;
	mutex_unlock(&mgr->lock);
	return -ENOENT;
}

/**
 * object_registry_release() - Free an entry when its last reference is dropped
 * @ref: Reference counter embedded in the entry being freed.
 *
 * Use this function only as the kref_put() callback. It runs once the
 * reference count reaches zero, after the entry has been unlinked, and
 * frees both the copied name and the entry. It does not access the manager.
 *
 * Context: Runs in the context of the final kref_put(). Does not sleep
 * or acquire the manager mutex.
 */
void object_registry_release(struct kref *ref)
{
	struct object_registry *entry = container_of(ref, struct object_registry, refcount);

	kfree(entry->name);
	kfree(entry);
}

/**
 * object_registry_remove() - Unlink an entry and drop the registry reference
 * @id: Identifier to remove.
 * @mgr: Initialized registry manager.
 *
 * Unlinks the entry under the manager mutex, then drops the registry's
 * reference after releasing the mutex. The ID can be reused once unlinked.
 * Existing caller references keep the old entry alive until the last
 * reference is dropped.
 *
 * Context: Process context. May sleep. Takes and releases the manager mutex.
 * Return: %0 on success, %-ENOENT if @id is not registered, or %-EINVAL
 * if @mgr is %NULL.
 */
int object_registry_remove(u64 id, struct registry_manager *mgr)
{
	if (!mgr) {
		pr_err("registry_manager is NULL: mgr=%p\n", mgr);
		return -EINVAL;
	}

	struct object_registry *entry;

	mutex_lock(&mgr->lock);
	list_for_each_entry(entry, &mgr->head, node) {
		if (entry->id == id) {
			list_del(&entry->node);
			mutex_unlock(&mgr->lock);
			kref_put(&entry->refcount, object_registry_release);
			return 0;
		}
	}

	mutex_unlock(&mgr->lock);
	return -ENOENT;
}

/**
 * object_registry_count() - Count the currently registered entries
 * @mgr: Initialized registry manager.
 * @out_count: Writable location for the count.
 *
 * The result is a snapshot taken under the manager mutex. Concurrent
 * operations can change the registry after the mutex is released. Entries
 * already unlinked are excluded even if callers still hold references.
 * The output is left unchanged on failure.
 *
 * Context: Process context. May sleep. Takes and releases the manager mutex.
 * Return: %0 on success or %-EINVAL if @mgr or @out_count is %NULL.
 */
int object_registry_count(struct registry_manager *mgr, u64 *out_count)
{
	if (!mgr || !out_count) {
		pr_err("registry_manager or out_count is NULL: mgr=%p, out_count=%p\n", mgr, out_count);
		return -EINVAL;
	}

	u64 count = 0;
	struct object_registry *entry;

	mutex_lock(&mgr->lock);
	list_for_each_entry(entry, &mgr->head, node) {
		count++;
	}
	mutex_unlock(&mgr->lock);

	*out_count = count;
	return 0;
}

/**
 * object_registry_clear() - Unlink all entries and drop their registry references
 * @mgr: Initialized registry manager.
 *
 * Unlinks all entries and drops their registry references under the manager
 * mutex. Entries with outstanding caller references remain alive. The
 * manager remains initialized and can accept new entries after unlock.
 *
 * Context: Process context. May sleep. Takes and releases the manager mutex.
 * Return: %0 on success, including an empty registry, or %-EINVAL if @mgr
 * is %NULL.
 */
int object_registry_clear(struct registry_manager *mgr)
{
	if (!mgr) {
		pr_err("registry_manager is NULL: mgr=%p\n", mgr);
		return -EINVAL;
	}

	struct object_registry *entry, *tmp;

	mutex_lock(&mgr->lock);
	list_for_each_entry_safe(entry, tmp, &mgr->head, node) {
		list_del(&entry->node);
		kref_put(&entry->refcount, object_registry_release);
	}
	mutex_unlock(&mgr->lock);

	return 0;
}
