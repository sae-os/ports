/* Private search.h subset for elfutils' raw chunk index. The caller locks it. */
#pragma once
#include <stdlib.h>

struct eu_node {
    const void *key;
    void *child[2];
};
typedef int (*eu_compare)(const void *, const void *);

static void **eu_slot(const void *key, void **root, eu_compare cmp) {
    while (*root) {
        struct eu_node *node = *root;
        int order = cmp(key, node->key);
        if (!order) break;
        root = &node->child[order > 0];
    }
    return root;
}

static void *tfind(const void *key, void **root, eu_compare cmp) {
    return *eu_slot(key, root, cmp);
}

static void *tsearch(const void *key, void **root, eu_compare cmp) {
    void **slot = eu_slot(key, root, cmp);
    if (!*slot) {
        struct eu_node *node = calloc(1, sizeof *node);
        if (!node) return NULL;
        node->key = key;
        *slot = node;
    }
    return *slot;
}

static void *tdelete(const void *key, void **root, eu_compare cmp) {
    void **slot = eu_slot(key, root, cmp);
    struct eu_node *node = *slot;
    if (!node) return NULL;
    void **left = &node->child[0];
    while (*left) left = &((struct eu_node *)*left)->child[1];
    *left = node->child[1];
    *slot = node->child[0];
    free(node);
    return slot;
}

static void tdestroy(void *root, void (*release)(void *)) {
    /* Rotate left children up to avoid recursion on sorted file offsets. */
    while (root) {
        struct eu_node *node = root, *left = node->child[0];
        if (left) {
            node->child[0] = left->child[1];
            left->child[1] = node;
            root = left;
        } else {
            root = node->child[1];
            release((void *)node->key);
            free(node);
        }
    }
}
