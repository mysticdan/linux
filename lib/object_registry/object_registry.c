// SPDX-License-Identifier: GPL-2.0-only

#include "object_registry.h"
#include <linux/slab.h>
#include <linux/errno.h>
#include <linux/printk.h>
#include <linux/string.h>

int object_registry_insert(u64 id, char const *name, struct list_head *head)
{
    if (!head || !name){
        pr_err("list_head or name is NULL: head=%p, name=%p\n", head, name);
        return -EINVAL;
    }

    if (id < 0 || id > U64_MAX){
        pr_err("Invalid ID range: %llu\n", id);
        return -EINVAL;
    }

    struct object_registry *entry;
    int ret = object_registry_find(id, head, &entry);
    if (ret == 0) {
        pr_warn("Entry with ID=%llu already exists, skipping insertion\n", id);
        return -EEXIST;
    } else if (ret != -ENOENT) {
        pr_err("Error occurred while searching for ID=%llu: %d\n", id, ret);
        return ret;
    }

    entry = kzalloc(sizeof(struct object_registry), GFP_KERNEL);
    if (!entry){
        pr_err("Failed to allocate memory for object_registry entry\n");
        return -ENOMEM;
    }

    entry->id = id;
    entry->name = kstrdup(name, GFP_KERNEL);
    if (!entry->name){
        pr_err("Failed to allocate memory for name string\n");
        kfree(entry);
        return -ENOMEM;
    }
    INIT_LIST_HEAD(&entry->node);
    list_add_tail(&entry->node, head);

    return 0;
}

int object_registry_find(u64 id, struct list_head *head, struct object_registry **out)
{
    if (!head || !out){
        pr_err("list_head or out is NULL: head=%p, out=%p\n", head, out);
        return -EINVAL;
    }

    struct object_registry *entry;

    list_for_each_entry(entry, head, node) {
        if (entry->id == id) {
            *out = entry;
            return 0;
        }
    }

    pr_info("Entry with ID=%llu not found\n", id);
    return -ENOENT;
}

int object_registry_remove(u64 id, struct list_head *head)
{
    if (!head){
        pr_err("list_head is NULL: head=%p\n", head);
        return -EINVAL;
    }

    struct object_registry *entry;

    list_for_each_entry(entry, head, node) {
        if (entry->id == id) {
            list_del(&entry->node);
            kfree(entry->name);
            kfree(entry);
            return 0;
        }
    }

    pr_info("Entry with ID=%llu not found for removal\n", id);
    return -ENOENT;
}

int object_registry_count(struct list_head *head, u64 *out_count)
{
    if (!head || !out_count){
        pr_err("list_head or out_count is NULL: head=%p, out_count=%p\n", head, out_count);
        return -EINVAL;
    }

    u64 count = 0;
    struct object_registry *entry;

    list_for_each_entry(entry, head, node) {
        count++;
    }

    *out_count = count;
    return 0;
}

int object_registry_clear(struct list_head *head)
{
    if (!head){
        pr_err("list_head is NULL: head=%p\n", head);
        return -EINVAL;
    }

    struct object_registry *entry, *tmp;

    list_for_each_entry_safe(entry, tmp, head, node) {
        list_del(&entry->node);
        kfree(entry->name);
        kfree(entry);
    }

    return 0;
}