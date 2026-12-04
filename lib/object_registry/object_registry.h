/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef _LINUX_OBJECT_REGISTRY_H
#define _LINUX_OBJECT_REGISTRY_H

#include <linux/list.h>
#include <linux/types.h>

struct object_registry {
    u64 id;
    char const *name;

    struct list_head node;
};

int object_registry_insert(char const *name, struct list_head *head);
int object_registry_find(u64 id, struct list_head *head, struct object_registry **out);
int object_registry_remove(u64 id, struct list_head *head);
int object_registry_get_id(struct list_head *head, u64 *out_id);
int object_registry_count(struct list_head *head, u64 *out_count);
int object_registry_clear(struct list_head *head);

#endif