// SPDX-License-Identifier: GPL-2.0-only

#include "object_registry.h"
#include <linux/slab.h>
#include <linux/errno.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/container_of.h>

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

void object_registry_release(struct kref *ref)
{
	struct object_registry *entry = container_of(ref, struct object_registry, refcount);

	kfree(entry->name);
	kfree(entry);
}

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
