#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>
#include <linux/binder.h>
#include "protocol.h"

#define CONTAINER_OF(pointerValue, kind, field) ((kind *) ((char *) (pointerValue) - offsetof(kind, field)))
#define ALIGN_UP(val, limitInfo) (((val) + (limitInfo) - 1) & ~((uint32_t) (limitInfo) - 1))

#define LOOP_REGISTERED 0x01
#define LOOP_ENTERED 0x02

typedef struct Liste {
    struct Liste *prev;
    struct Liste *nextItem;
} Liste;

enum {
    WORK_TRANSACTION,
    WORK_COMPLETE,
    WORK_NODE,
    WORK_DEAD,
    WORK_DEAD_AND_CLEAR,
    WORK_CLEARED
};

typedef struct WorkItem {
    Liste bag;
    int kind;
} WorkItem;

typedef struct BinderProcess BinderProcess;
typedef struct BinderThread BinderThread;
typedef struct Transaction Transaction;

typedef struct BinderNode {
    WorkItem work;
    Liste process_link;
    Liste refs;
    Liste async_list;
    BinderProcess *process;
    uint32_t ptrVal;
    uint32_t cookieValue;
    int internal_strong;
    int local_strong;
    int local_weak;
    int has_strong;
    int has_weak;
    int pending_strong;
    int pending_weak;
    int has_async;
    int accept_fds;
} BinderNode;

typedef struct DeathNotice {
    WorkItem work;
    uint32_t cookieValue;
} DeathNotice;

typedef struct Ref {
    Liste process_link;
    Liste node_link;
    BinderProcess *process;
    BinderNode *nodeRef;
    uint32_t handleId;
    int strong;
    int weakRef;
    DeathNotice *death;
} Ref;

typedef struct BufferNode {
    Liste bag;
    uint32_t pos;
    uint32_t span;
    uint32_t payload_size;
    uint32_t offsetList_size;
    unsigned char *copyBuf;
    Transaction *txn;
    BinderNode *dest;
    int async_list;
    int held_fds[CB_MAX_FDS];
    uint32_t held_fd_count;
} BufferNode;

struct Transaction {
    WorkItem work;
    BinderThread *from_thread;
    BinderThread *to_thread;
    Transaction *from_parent;
    Transaction *to_parent;
    BinderProcess *target_process;
    BufferNode *buf;
    uint32_t kod;
    uint32_t flagSet;
    uint32_t sender_uid;
};

struct BinderThread {
    Liste bag;
    BinderProcess *process;
    int loop;
    Transaction *txnStack;
    Liste todo;
    uint32_t err;
    uint32_t err2;
    int output;
    int retCode;
};

struct BinderProcess {
    Liste bag;
    pid_t pid;
    int pidfd;
    uint32_t uid;
    uint32_t map_base;
    uint32_t map_size;
    unsigned char *local_map;
    Liste threads;
    Liste nodes;
    Liste refs;
    Liste audio_bufs;
    Liste todo;
    Liste delivered_deaths;
    uint32_t maxVal;
    uint32_t wanted;
    uint32_t started_count;
    uint32_t ready;
    int is_dead;
    int refCount;
};

static pthread_mutex_t lockObj = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wasChanged = PTHREAD_COND_INITIALIZER;
static Liste processes;
static BinderNode *manager;

static void list_init(Liste *l)
{
    l->prev = l;
    l->nextItem = l;
}

static int empty(const Liste *l)
{
    return l->nextItem == l;
}

static void list_insert(Liste *newVal, Liste *prev, Liste *nextItem)
{
    newVal->prev = prev;
    newVal->nextItem = nextItem;
    prev->nextItem = newVal;
    nextItem->prev = newVal;
}

static void list_append(Liste *head, Liste *newVal)
{
    list_insert(newVal, head->prev, head);
}

static void list_remove(Liste *l)
{
    l->prev->nextItem = l->nextItem;
    l->nextItem->prev = l->prev;
    list_init(l);
}

static void enqueue_work(Liste *queue, WorkItem *work)
{
    list_append(queue, &work->bag);
    pthread_cond_broadcast(&wasChanged);
}

static BinderNode *find_node(BinderProcess *process, uint32_t ptrVal)
{
    Liste *l;
    for (l = process->nodes.nextItem; l != &process->nodes; l = l->nextItem) {
        BinderNode *d = CONTAINER_OF(l, BinderNode, process_link);
        if (d->ptrVal == ptrVal)
            return d;
    }
    return NULL;
}

static BinderNode *new_node(BinderProcess *process, uint32_t ptrVal, uint32_t cookieValue)
{
    BinderNode *d = (BinderNode *) calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    d->work.kind = WORK_NODE;
    list_init(&d->work.bag);
    list_init(&d->refs);
    list_init(&d->async_list);
    d->process = process;
    d->ptrVal = ptrVal;
    d->cookieValue = cookieValue;
    list_append(&process->nodes, &d->process_link);
    return d;
}

static void destroy_node(BinderNode *d)
{
    list_remove(&d->work.bag);
    list_remove(&d->process_link);
    if (manager == d)
        manager = NULL;
    free(d);
}

static int node_inc_ref(BinderNode *d, int strong, int inner, Liste *queue)
{
    if (strong) {
        if (inner)
            d->internal_strong++;
        else
            d->local_strong++;
        if (!d->has_strong && queue) {
            list_remove(&d->work.bag);
            enqueue_work(queue, &d->work);
        }
    } else {
        if (!inner)
            d->local_weak++;
        if (!d->has_weak && empty(&d->work.bag) && queue)
            enqueue_work(queue, &d->work);
    }
    return 0;
}

static void node_dec_ref(BinderNode *d, int strong, int inner)
{
    if (strong) {
        if (inner)
            d->internal_strong--;
        else
            d->local_strong--;
        if (d->local_strong || d->internal_strong)
            return;
    } else {
        if (!inner)
            d->local_weak--;
        if (d->local_weak || !empty(&d->refs))
            return;
    }
    if (d->process && (d->has_strong || d->has_weak)) {
        if (empty(&d->work.bag))
            enqueue_work(&d->process->todo, &d->work);
    } else if (empty(&d->refs) && !d->local_strong && !d->local_weak && !d->internal_strong) {
        destroy_node(d);
    }
}

static Ref *find_ref(BinderProcess *process, uint32_t handleId)
{
    Liste *l;
    for (l = process->refs.nextItem; l != &process->refs; l = l->nextItem) {
        Ref *r = CONTAINER_OF(l, Ref, process_link);
        if (r->handleId == handleId)
            return r;
    }
    return NULL;
}

static Ref *get_ref(BinderProcess *process, BinderNode *nodeRef)
{
    Liste *l;
    Ref *r;
    uint32_t handleId = nodeRef == manager ? 0 : 1;
    for (l = process->refs.nextItem; l != &process->refs; l = l->nextItem) {
        r = CONTAINER_OF(l, Ref, process_link);
        if (r->nodeRef == nodeRef)
            return r;
    }
    for (l = process->refs.nextItem; l != &process->refs; l = l->nextItem) {
        r = CONTAINER_OF(l, Ref, process_link);
        if (r->handleId > handleId)
            break;
        handleId = r->handleId + 1;
    }
    r = (Ref *) calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    r->process = process;
    r->nodeRef = nodeRef;
    r->handleId = handleId;
    list_insert(&r->process_link, l->prev, l);
    list_append(&nodeRef->refs, &r->node_link);
    return r;
}

static void delete_ref(Ref *r)
{
    BinderNode *d = r->nodeRef;
    list_remove(&r->process_link);
    if (r->strong)
        node_dec_ref(d, 1, 1);
    list_remove(&r->node_link);
    if (r->death) {
        list_remove(&r->death->work.bag);
        free(r->death);
    }
    free(r);
    node_dec_ref(d, 0, 1);
}

static void inc_ref(Ref *r, int strong, Liste *queue)
{
    if (strong) {
        if (!r->strong)
            node_inc_ref(r->nodeRef, 1, 1, queue);
        r->strong++;
    } else {
        if (!r->weakRef)
            node_inc_ref(r->nodeRef, 0, 1, queue);
        r->weakRef++;
    }
}

static void dec_ref(Ref *r, int strong)
{
    if (strong) {
        if (!r->strong)
            return;
        if (!--r->strong)
            node_dec_ref(r->nodeRef, 1, 1);
    } else {
        if (!r->weakRef)
            return;
        r->weakRef--;
    }
    if (!r->strong && !r->weakRef)
        delete_ref(r);
}

static int write_target_map(BinderProcess *s, uint32_t offset, const void *srcRef, uint32_t span)
{
    if (!span)
        return 1;
    if (!s->local_map || offset > s->map_size || span > s->map_size - offset)
        return 0;
    memcpy(s->local_map + offset, srcRef, span);
    return 1;
}

static BufferNode *alloc_binder_buf(BinderProcess *s, uint32_t payload_size, uint32_t offsetList_size, int async_list)
{
    uint64_t wanted = (uint64_t) ALIGN_UP(payload_size, 4) + offsetList_size;
    uint32_t span;
    uint32_t candidate = 0;
    Liste *l;
    BufferNode *t;
    if (!s->local_map || payload_size > s->map_size || offsetList_size > s->map_size || wanted > s->map_size)
        return NULL;
    span = ALIGN_UP((uint32_t) wanted, 8);
    if (!span)
        span = 8;
    for (l = s->audio_bufs.nextItem; l != &s->audio_bufs; l = l->nextItem) {
        BufferNode *curItem = CONTAINER_OF(l, BufferNode, bag);
        if (curItem->pos - candidate >= span)
            break;
        candidate = curItem->pos + curItem->span;
    }
    if (l == &s->audio_bufs && s->map_size - candidate < span)
        return NULL;
    t = (BufferNode *) calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->copyBuf = (unsigned char *) calloc(1, span);
    if (!t->copyBuf) {
        free(t);
        return NULL;
    }
    t->pos = candidate;
    t->span = span;
    t->payload_size = payload_size;
    t->offsetList_size = offsetList_size;
    t->async_list = async_list;
    list_insert(&t->bag, l->prev, l);
    return t;
}

static void free_binder_buf(BufferNode *t)
{
    uint32_t i;
    for (i = 0; i < t->held_fd_count; i++) {
        if (t->held_fds[i] >= 0)
            close(t->held_fds[i]);
    }
    list_remove(&t->bag);
    free(t->copyBuf);
    free(t);
}

static void release_buf_objects(BinderProcess *s, BufferNode *t, uint32_t itemCount)
{
    const uint32_t *offsetList = (const uint32_t *) (t->copyBuf + ALIGN_UP(t->payload_size, 4));
    uint32_t i;
    if (t->dest)
        node_dec_ref(t->dest, 1, 0);
    for (i = 0; i < itemCount; i++) {
        struct flat_binder_object *n;
        if (offsetList[i] > t->payload_size || t->payload_size - offsetList[i] < sizeof(*n))
            continue;
        n = (struct flat_binder_object *) (t->copyBuf + offsetList[i]);
        if (n->type == BINDER_TYPE_BINDER || n->type == BINDER_TYPE_WEAK_BINDER) {
            BinderNode *d = find_node(s, (uint32_t) (uintptr_t) n->binder);
            if (d)
                node_dec_ref(d, n->type == BINDER_TYPE_BINDER, 0);
        } else if (n->type == BINDER_TYPE_HANDLE || n->type == BINDER_TYPE_WEAK_HANDLE) {
            Ref *r = find_ref(s, (uint32_t) n->handle);
            if (r)
                dec_ref(r, n->type == BINDER_TYPE_HANDLE);
        }
    }
}

static void pop_txn(BinderThread *dest, Transaction *t)
{
    if (dest) {
        dest->txnStack = t->from_parent;
        t->from_thread = NULL;
    }
    if (t->buf)
        t->buf->txn = NULL;
    free(t);
}

static void send_failed_reply(Transaction *t, uint32_t kod)
{
    for (;;) {
        BinderThread *dest = t->from_thread;
        if (dest) {
            if (dest->err != BR_OK && dest->err2 == BR_OK) {
                dest->err2 = dest->err;
                dest->err = BR_OK;
            }
            if (dest->err == BR_OK) {
                pop_txn(dest, t);
                dest->err = kod;
                pthread_cond_broadcast(&wasChanged);
            }
            return;
        } else {
            Transaction *upper = t->from_parent;
            pop_txn(NULL, t);
            if (!upper)
                return;
            t = upper;
        }
    }
}

static int find_recv_fd(const struct ub_fd *fds, const int *recv_fds, uint32_t itemCount, long fd)
{
    uint32_t i;
    for (i = 0; i < itemCount; i++) {
        if (fds[i].fd == fd)
            return recv_fds[i];
    }
    return -1;
}

static void do_txn(BinderProcess *s, BinderThread *thread, const struct binder_transaction_data *tr, int response,
                   const unsigned char *payload_data, const unsigned char *offsets_data,
                   const struct ub_fd *fds, const int *recv_fds, uint32_t fd_count)
{
    Transaction *t = NULL;
    Transaction *replied_txn = NULL;
    WorkItem *isOk = NULL;
    BinderThread *target_thread = NULL;
    BinderProcess *target_process;
    BinderNode *target_node = NULL;
    Liste *queue;
    BufferNode *buf = NULL;
    uint32_t *offsetList;
    uint32_t offset_count;
    uint32_t i = 0;
    uint32_t reply_code = BR_FAILED_REPLY;
    int one_way = (tr->flags & TF_ONE_WAY) != 0;

    if (response) {
        replied_txn = thread->txnStack;
        if (!replied_txn || replied_txn->to_thread != thread)
            goto err_stack;
        thread->txnStack = replied_txn->to_parent;
        target_thread = replied_txn->from_thread;
        if (!target_thread) {
            reply_code = BR_DEAD_REPLY;
            goto err;
        }
        if (target_thread->txnStack != replied_txn) {
            replied_txn = NULL;
            target_thread = NULL;
            goto err;
        }
        target_process = target_thread->process;
    } else {
        if (tr->target.handle) {
            Ref *r = find_ref(s, (uint32_t) tr->target.handle);
            if (!r)
                goto err;
            target_node = r->nodeRef;
        } else {
            target_node = manager;
        }
        if (!target_node || !target_node->process) {
            reply_code = BR_DEAD_REPLY;
            goto err;
        }
        target_process = target_node->process;
        if (!one_way && thread->txnStack) {
            Transaction *tmpItem = thread->txnStack;
            if (tmpItem->to_thread != thread)
                goto err;
            while (tmpItem) {
                if (tmpItem->from_thread && tmpItem->from_thread->process == target_process)
                    target_thread = tmpItem->from_thread;
                tmpItem = tmpItem->from_parent;
            }
        }
    }

    t = (Transaction *) calloc(1, sizeof(*t));
    isOk = (WorkItem *) calloc(1, sizeof(*isOk));
    if (!t || !isOk)
        goto err;
    buf = alloc_binder_buf(target_process, (uint32_t) tr->data_size, (uint32_t) tr->offsets_size, !response && one_way);
    if (!buf)
        goto err;

    t->work.kind = WORK_TRANSACTION;
    list_init(&t->work.bag);
    t->from_thread = (!response && !one_way) ? thread : NULL;
    t->sender_uid = s->uid;
    t->target_process = target_process;
    t->to_thread = target_thread;
    t->kod = tr->code;
    t->flagSet = tr->flags;
    t->buf = buf;
    buf->txn = t;
    buf->dest = target_node;
    if (target_node)
        node_inc_ref(target_node, 1, 0, NULL);

    offsetList = (uint32_t *) (buf->copyBuf + ALIGN_UP(buf->payload_size, 4));
    if (buf->payload_size)
        memcpy(buf->copyBuf, payload_data, buf->payload_size);
    if (buf->offsetList_size)
        memcpy(offsetList, offsets_data, buf->offsetList_size);

    offset_count = buf->offsetList_size / sizeof(uint32_t);
    for (i = 0; i < offset_count; i++) {
        struct flat_binder_object *n;
        if (offsetList[i] > buf->payload_size || buf->payload_size - offsetList[i] < sizeof(*n))
            goto err_buf;
        n = (struct flat_binder_object *) (buf->copyBuf + offsetList[i]);
        if (n->type == BINDER_TYPE_BINDER || n->type == BINDER_TYPE_WEAK_BINDER) {
            uint32_t ptrVal = (uint32_t) (uintptr_t) n->binder;
            uint32_t cookieValue = (uint32_t) (uintptr_t) n->cookie;
            BinderNode *d = find_node(s, ptrVal);
            Ref *r;
            int strong = n->type == BINDER_TYPE_BINDER;
            if (!d) {
                d = new_node(s, ptrVal, cookieValue);
                if (!d)
                    goto err_buf;
                d->accept_fds = (n->flags & FLAT_BINDER_FLAG_ACCEPTS_FDS) != 0;
            }
            if (d->cookieValue != cookieValue)
                goto err_buf;
            r = get_ref(target_process, d);
            if (!r)
                goto err_buf;
            n->type = strong ? BINDER_TYPE_HANDLE : BINDER_TYPE_WEAK_HANDLE;
            n->handle = (long) r->handleId;
            inc_ref(r, strong, &thread->todo);
        } else if (n->type == BINDER_TYPE_HANDLE || n->type == BINDER_TYPE_WEAK_HANDLE) {
            Ref *r = find_ref(s, (uint32_t) n->handle);
            int strong = n->type == BINDER_TYPE_HANDLE;
            BinderNode *d;
            if (!r)
                goto err_buf;
            d = r->nodeRef;
            if (d->process == target_process) {
                n->type = strong ? BINDER_TYPE_BINDER : BINDER_TYPE_WEAK_BINDER;
                n->binder = (void *) (uintptr_t) d->ptrVal;
                n->cookie = (void *) (uintptr_t) d->cookieValue;
                node_inc_ref(d, strong, 0, NULL);
            } else {
                Ref *newVal = get_ref(target_process, d);
                if (!newVal)
                    goto err_buf;
                n->handle = (long) newVal->handleId;
                inc_ref(newVal, strong, NULL);
            }
        } else if (n->type == BINDER_TYPE_FD) {
            int src_fd = find_recv_fd(fds, recv_fds, fd_count, n->handle);
            int dup_fd;
            if (response ? !(replied_txn->flagSet & TF_ACCEPT_FDS) : !target_node->accept_fds)
                goto err_buf;
            if (src_fd < 0 || buf->held_fd_count >= CB_MAX_FDS)
                goto err_buf;
            dup_fd = fcntl(src_fd, F_DUPFD_CLOEXEC, 0);
            if (dup_fd < 0)
                goto err_buf;
            n->handle = (long) buf->held_fd_count;
            buf->held_fds[buf->held_fd_count++] = dup_fd;
        } else {
            goto err_buf;
        }
    }

    if (!write_target_map(target_process, buf->pos, buf->copyBuf,
                          ALIGN_UP(buf->payload_size, 4) + buf->offsetList_size))
        goto err_buf;

    queue = target_thread ? &target_thread->todo : &target_process->todo;
    if (response) {
        pop_txn(target_thread, replied_txn);
    } else if (!one_way) {
        t->from_parent = thread->txnStack;
        thread->txnStack = t;
    } else {
        if (target_node->has_async)
            queue = &target_node->async_list;
        else
            target_node->has_async = 1;
    }
    enqueue_work(queue, &t->work);
    isOk->kind = WORK_COMPLETE;
    enqueue_work(&thread->todo, isOk);
    return;

err_buf:
    release_buf_objects(target_process, buf, i);
    free_binder_buf(buf);
err:
    free(t);
    free(isOk);
    if (replied_txn) {
        thread->err = BR_TRANSACTION_COMPLETE;
        send_failed_reply(replied_txn, reply_code);
    } else {
        thread->err = reply_code;
    }
    return;
err_stack:
    thread->err = BR_FAILED_REPLY;
}

static Liste *self_or_process(BinderThread *thread)
{
    return (thread->loop & (LOOP_REGISTERED | LOOP_ENTERED)) ? &thread->todo : &thread->process->todo;
}

static void free_user_buf(BinderProcess *s, BinderThread *thread, uint32_t addr)
{
    Liste *l;
    BufferNode *t = NULL;
    for (l = s->audio_bufs.nextItem; l != &s->audio_bufs; l = l->nextItem) {
        BufferNode *candidate = CONTAINER_OF(l, BufferNode, bag);
        if (s->map_base + candidate->pos == addr) {
            t = candidate;
            break;
        }
    }
    if (!t)
        return;
    if (t->txn) {
        t->txn->buf = NULL;
        t->txn = NULL;
    }
    if (t->async_list && t->dest) {
        if (empty(&t->dest->async_list)) {
            t->dest->has_async = 0;
        } else {
            Liste *first = t->dest->async_list.nextItem;
            list_remove(first);
            list_append(&thread->todo, first);
        }
    }
    release_buf_objects(s, t, t->offsetList_size / sizeof(uint32_t));
    free_binder_buf(t);
}

static int writeOut(BinderProcess *s, BinderThread *thread, const unsigned char *wbuf, uint32_t wlen,
                    uint32_t *consumed, const unsigned char *pbuf, uint32_t plen,
                    const struct ub_fd *fds, const int *recv_fds, uint32_t fd_count)
{
    uint32_t ppos = 0;
    while (*consumed < wlen && thread->err == BR_OK) {
        uint32_t run_command;
        union {
            struct binder_transaction_data tr;
            struct binder_ptr_cookie ptr_cookie;
            uint32_t itemCount[4];
        } payload;
        uint32_t payload_size;
        if (wlen - *consumed < sizeof(run_command))
            return -EFAULT;
        memcpy(&run_command, wbuf + *consumed, sizeof(run_command));
        payload_size = _IOC_SIZE(run_command);
        if (payload_size > sizeof(payload) || wlen - *consumed - sizeof(run_command) < payload_size)
            return -EINVAL;
        memcpy(&payload, wbuf + *consumed + sizeof(run_command), payload_size);
        *consumed += sizeof(run_command) + payload_size;

        switch (run_command) {
        case BC_INCREFS:
        case BC_ACQUIRE:
        case BC_RELEASE:
        case BC_DECREFS: {
            uint32_t handleId = payload.itemCount[0];
            int strong = run_command == BC_ACQUIRE || run_command == BC_RELEASE;
            Ref *r;
            if (!handleId && manager && (run_command == BC_INCREFS || run_command == BC_ACQUIRE))
                r = get_ref(s, manager);
            else
                r = find_ref(s, handleId);
            if (!r)
                break;
            if (run_command == BC_INCREFS || run_command == BC_ACQUIRE)
                inc_ref(r, strong, NULL);
            else
                dec_ref(r, strong);
            break;
        }
        case BC_INCREFS_DONE:
        case BC_ACQUIRE_DONE: {
            BinderNode *d = find_node(s, (uint32_t) (uintptr_t) payload.ptr_cookie.ptr);
            if (!d || d->cookieValue != (uint32_t) (uintptr_t) payload.ptr_cookie.cookie)
                break;
            if (run_command == BC_ACQUIRE_DONE) {
                if (!d->pending_strong)
                    break;
                d->pending_strong = 0;
            } else {
                if (!d->pending_weak)
                    break;
                d->pending_weak = 0;
            }
            node_dec_ref(d, run_command == BC_ACQUIRE_DONE, 0);
            break;
        }
        case BC_FREE_BUFFER:
            free_user_buf(s, thread, payload.itemCount[0]);
            break;
        case BC_TRANSACTION:
        case BC_REPLY: {
            uint32_t dsize = (uint32_t) payload.tr.data_size;
            uint32_t osize = (uint32_t) payload.tr.offsets_size;
            if (dsize > plen - ppos || osize > plen - ppos - dsize)
                return -EFAULT;
            do_txn(s, thread, &payload.tr, run_command == BC_REPLY,
                   pbuf + ppos, pbuf + ppos + dsize, fds, recv_fds, fd_count);
            ppos += dsize + osize;
            break;
        }
        case BC_REGISTER_LOOPER:
            if (!(thread->loop & LOOP_ENTERED) && s->wanted) {
                s->wanted--;
                s->started_count++;
            }
            thread->loop |= LOOP_REGISTERED;
            break;
        case BC_ENTER_LOOPER:
            thread->loop |= LOOP_ENTERED;
            break;
        case BC_EXIT_LOOPER:
            break;
        case BC_REQUEST_DEATH_NOTIFICATION:
        case BC_CLEAR_DEATH_NOTIFICATION: {
            Ref *r = find_ref(s, payload.itemCount[0]);
            uint32_t cookieValue = payload.itemCount[1];
            if (!r)
                break;
            if (run_command == BC_REQUEST_DEATH_NOTIFICATION) {
                DeathNotice *o;
                if (r->death)
                    break;
                o = (DeathNotice *) calloc(1, sizeof(*o));
                if (!o)
                    break;
                list_init(&o->work.bag);
                o->cookieValue = cookieValue;
                r->death = o;
                if (!r->nodeRef->process) {
                    o->work.kind = WORK_DEAD;
                    enqueue_work(self_or_process(thread), &o->work);
                }
            } else {
                DeathNotice *o = r->death;
                if (!o || o->cookieValue != cookieValue)
                    break;
                r->death = NULL;
                if (empty(&o->work.bag)) {
                    o->work.kind = WORK_CLEARED;
                    enqueue_work(self_or_process(thread), &o->work);
                } else {
                    o->work.kind = WORK_DEAD_AND_CLEAR;
                }
            }
            break;
        }
        case BC_DEAD_BINDER_DONE: {
            Liste *l;
            for (l = s->delivered_deaths.nextItem; l != &s->delivered_deaths; l = l->nextItem) {
                DeathNotice *o = CONTAINER_OF(l, DeathNotice, work.bag);
                if (o->cookieValue == payload.itemCount[0]) {
                    list_remove(&o->work.bag);
                    if (o->work.kind == WORK_DEAD_AND_CLEAR) {
                        o->work.kind = WORK_CLEARED;
                        enqueue_work(self_or_process(thread), &o->work);
                    }
                    break;
                }
            }
            break;
        }
        default:
            return -EINVAL;
        }
    }
    return 0;
}

static void put_bytes(unsigned char *output, uint32_t *loc, const void *payload, uint32_t span)
{
    memcpy(output + *loc, payload, span);
    *loc += span;
}

static void put_u32(unsigned char *output, uint32_t *loc, uint32_t val)
{
    put_bytes(output, loc, &val, sizeof(val));
}

static int readIn(BinderProcess *s, BinderThread *thread, uint32_t read_cap, uint32_t prev_consumed,
                  unsigned char *output, uint32_t *out_len, int *out_fds, uint32_t *out_fd_count)
{
    uint32_t loc = 0;
    uint32_t limitInfo;
    uint32_t head_pos = 0;
    int process_work;
    *out_len = 0;
    *out_fd_count = 0;
    if (read_cap < 8)
        return 0;
    limitInfo = read_cap < 1024 ? read_cap : 1024;
    if (prev_consumed == 0)
        put_u32(output, &loc, BR_NOOP);
    head_pos = loc;

retry:
    process_work = !thread->txnStack && empty(&thread->todo);
    if (thread->err != BR_OK) {
        if (thread->err2 != BR_OK) {
            put_u32(output, &loc, thread->err2);
            thread->err2 = BR_OK;
            if (limitInfo - loc < 4)
                goto done;
        }
        put_u32(output, &loc, thread->err);
        thread->err = BR_OK;
        goto done;
    }

    if (process_work)
        s->ready++;
    while (!s->is_dead && !thread->retCode && thread->err == BR_OK && empty(&thread->todo) && !(process_work && !empty(&s->todo)))
        pthread_cond_wait(&wasChanged, &lockObj);
    if (process_work)
        s->ready--;
    if (s->is_dead)
        return -ESRCH;
    if (thread->retCode)
        goto done;
    if (thread->err != BR_OK && empty(&thread->todo))
        goto retry;

    for (;;) {
        WorkItem *work;
        Transaction *t = NULL;
        if (!empty(&thread->todo))
            work = CONTAINER_OF(thread->todo.nextItem, WorkItem, bag);
        else if (process_work && !empty(&s->todo))
            work = CONTAINER_OF(s->todo.nextItem, WorkItem, bag);
        else {
            if (loc == head_pos)
                goto retry;
            break;
        }
        if (limitInfo - loc < sizeof(struct binder_transaction_data) + 4)
            break;

        switch (work->kind) {
        case WORK_TRANSACTION:
            t = CONTAINER_OF(work, Transaction, work);
            break;
        case WORK_COMPLETE:
            put_u32(output, &loc, BR_TRANSACTION_COMPLETE);
            list_remove(&work->bag);
            free(work);
            break;
        case WORK_NODE: {
            BinderNode *d = CONTAINER_OF(work, BinderNode, work);
            int strong = d->internal_strong || d->local_strong;
            int weakRef = !empty(&d->refs) || d->local_weak || strong;
            uint32_t run_command = BR_NOOP;
            if (weakRef && !d->has_weak) {
                run_command = BR_INCREFS;
                d->has_weak = 1;
                d->pending_weak = 1;
                d->local_weak++;
            } else if (strong && !d->has_strong) {
                run_command = BR_ACQUIRE;
                d->has_strong = 1;
                d->pending_strong = 1;
                d->local_strong++;
            } else if (!strong && d->has_strong) {
                run_command = BR_RELEASE;
                d->has_strong = 0;
            } else if (!weakRef && d->has_weak) {
                run_command = BR_DECREFS;
                d->has_weak = 0;
            }
            if (run_command != BR_NOOP) {
                put_u32(output, &loc, run_command);
                put_u32(output, &loc, d->ptrVal);
                put_u32(output, &loc, d->cookieValue);
            } else {
                list_remove(&work->bag);
                if (!weakRef && !strong)
                    destroy_node(d);
            }
            break;
        }
        case WORK_DEAD:
        case WORK_DEAD_AND_CLEAR:
        case WORK_CLEARED: {
            DeathNotice *o = CONTAINER_OF(work, DeathNotice, work);
            uint32_t run_command = work->kind == WORK_CLEARED ? BR_CLEAR_DEATH_NOTIFICATION_DONE : BR_DEAD_BINDER;
            put_u32(output, &loc, run_command);
            put_u32(output, &loc, o->cookieValue);
            list_remove(&work->bag);
            if (work->kind == WORK_CLEARED)
                free(o);
            else
                list_append(&s->delivered_deaths, &work->bag);
            if (run_command == BR_DEAD_BINDER)
                goto done;
            break;
        }
        }

        if (!t)
            continue;
        {
            struct binder_transaction_data tr;
            uint32_t run_command;
            uint32_t payload;
            uint32_t k;
            memset(&tr, 0, sizeof(tr));
            if (t->buf->dest) {
                tr.target.ptr = (void *) (uintptr_t) t->buf->dest->ptrVal;
                tr.cookie = (void *) (uintptr_t) t->buf->dest->cookieValue;
                run_command = BR_TRANSACTION;
            } else {
                run_command = BR_REPLY;
            }
            tr.code = t->kod;
            tr.flags = t->flagSet;
            tr.sender_euid = t->sender_uid;
            tr.sender_pid = t->from_thread ? t->from_thread->process->pid : 0;
            tr.data_size = t->buf->payload_size;
            tr.offsets_size = t->buf->offsetList_size;
            payload = s->map_base + t->buf->pos;
            tr.data.ptr.buffer = (const void *) (uintptr_t) payload;
            tr.data.ptr.offsets = (const void *) (uintptr_t) (payload + ALIGN_UP(t->buf->payload_size, 4));
            for (k = 0; k < t->buf->held_fd_count && *out_fd_count < CB_MAX_FDS; k++) {
                out_fds[(*out_fd_count)++] = t->buf->held_fds[k];
                t->buf->held_fds[k] = -1;
            }
            t->buf->held_fd_count = 0;
            put_u32(output, &loc, run_command);
            put_bytes(output, &loc, &tr, sizeof(tr));
            list_remove(&t->work.bag);
            if (run_command == BR_TRANSACTION && !(t->flagSet & TF_ONE_WAY)) {
                t->to_parent = thread->txnStack;
                t->to_thread = thread;
                thread->txnStack = t;
            } else {
                t->buf->txn = NULL;
                free(t);
            }
            break;
        }
    }

done:
    if (thread->retCode) {
        thread->retCode = 0;
    } else if (!s->wanted && !s->ready && s->started_count < s->maxVal && (thread->loop & (LOOP_REGISTERED | LOOP_ENTERED)) &&
        head_pos == 4) {
        uint32_t run_command = BR_SPAWN_LOOPER;
        s->wanted++;
        memcpy(output, &run_command, sizeof(run_command));
    }
    *out_len = loc;
    return 0;
}

static void free_work_list(Liste *queue)
{
    while (!empty(queue)) {
        WorkItem *work = CONTAINER_OF(queue->nextItem, WorkItem, bag);
        list_remove(&work->bag);
        if (work->kind == WORK_TRANSACTION) {
            Transaction *t = CONTAINER_OF(work, Transaction, work);
            if (t->buf && t->buf->dest && !(t->flagSet & TF_ONE_WAY)) {
                send_failed_reply(t, BR_DEAD_REPLY);
            } else {
                if (t->buf)
                    t->buf->txn = NULL;
                free(t);
            }
        } else if (work->kind == WORK_COMPLETE) {
            free(work);
        } else if (work->kind == WORK_CLEARED) {
            free(CONTAINER_OF(work, DeathNotice, work));
        }
    }
}

static void release_thread(BinderThread *thread)
{
    Transaction *t = thread->txnStack;
    Transaction *pending_reply = NULL;
    if (thread->output)
        return;
    thread->output = 1;
    if (t && t->to_thread == thread)
        pending_reply = t;
    while (t) {
        if (t->to_thread == thread) {
            t->target_process = NULL;
            t->to_thread = NULL;
            if (t->buf) {
                t->buf->txn = NULL;
                t->buf = NULL;
            }
            t = t->to_parent;
        } else if (t->from_thread == thread) {
            t->from_thread = NULL;
            t = t->from_parent;
        } else {
            break;
        }
    }
    thread->txnStack = NULL;
    if (pending_reply)
        send_failed_reply(pending_reply, BR_DEAD_REPLY);
    free_work_list(&thread->todo);
    list_remove(&thread->bag);
    pthread_cond_broadcast(&wasChanged);
}

static void release_process(BinderProcess *s)
{
    if (s->is_dead)
        return;
    s->is_dead = 1;
    list_remove(&s->bag);
    if (manager && manager->process == s)
        manager = NULL;
    while (!empty(&s->threads))
        release_thread(CONTAINER_OF(s->threads.nextItem, BinderThread, bag));
    while (!empty(&s->nodes)) {
        BinderNode *d = CONTAINER_OF(s->nodes.nextItem, BinderNode, process_link);
        list_remove(&d->process_link);
        list_remove(&d->work.bag);
        free_work_list(&d->async_list);
        if (empty(&d->refs)) {
            free(d);
        } else {
            Liste *l;
            d->process = NULL;
            d->local_strong = 0;
            d->local_weak = 0;
            for (l = d->refs.nextItem; l != &d->refs; l = l->nextItem) {
                Ref *r = CONTAINER_OF(l, Ref, node_link);
                if (r->death && empty(&r->death->work.bag)) {
                    r->death->work.kind = WORK_DEAD;
                    enqueue_work(&r->process->todo, &r->death->work);
                }
            }
        }
    }
    while (!empty(&s->refs))
        delete_ref(CONTAINER_OF(s->refs.nextItem, Ref, process_link));
    free_work_list(&s->todo);
    while (!empty(&s->delivered_deaths))
        list_remove(s->delivered_deaths.nextItem);
    while (!empty(&s->audio_bufs)) {
        BufferNode *t = CONTAINER_OF(s->audio_bufs.nextItem, BufferNode, bag);
        if (t->txn) {
            t->txn->buf = NULL;
            t->txn = NULL;
        }
        release_buf_objects(s, t, t->offsetList_size / sizeof(uint32_t));
        free_binder_buf(t);
    }
    pthread_cond_broadcast(&wasChanged);
}

static void process_released(BinderProcess *s)
{
    if (!--s->refCount) {
        if (s->local_map)
            munmap(s->local_map, s->map_size);
        if (s->pidfd >= 0)
            close(s->pidfd);
        free(s);
    }
}

static void *process_watcher(void *paramPtr)
{
    BinderProcess *s = (BinderProcess *) paramPtr;
    if (s->pidfd >= 0) {
        struct pollfd pfd;
        pfd.fd = s->pidfd;
        pfd.events = POLLIN;
        while (poll(&pfd, 1, -1) < 0 && errno == EINTR) {
        }
    } else {
        while (kill(s->pid, 0) == 0 || errno == EPERM)
            usleep(200000);
    }
    pthread_mutex_lock(&lockObj);
    release_process(s);
    process_released(s);
    pthread_mutex_unlock(&lockObj);
    return NULL;
}

static void attach_map(BinderProcess *s, uint32_t map_base, uint32_t map_size, int map_fd)
{
    void *mapped;
    if (map_fd < 0 || !map_size || s->local_map) {
        if (map_fd >= 0)
            close(map_fd);
        return;
    }
    mapped = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, map_fd, 0);
    close(map_fd);
    if (mapped == MAP_FAILED)
        return;
    s->map_base = map_base;
    s->map_size = map_size;
    s->local_map = (unsigned char *) mapped;
}

static int open_pidfd(pid_t pid)
{
#ifdef SYS_pidfd_open
    return (int) syscall(SYS_pidfd_open, pid, 0);
#else
    (void) pid;
    return -1;
#endif
}

static BinderProcess *get_process(pid_t pid, const struct cb_request *req, int map_fd)
{
    Liste *l;
    BinderProcess *s;
    pthread_t watcher;
    for (l = processes.nextItem; l != &processes; l = l->nextItem) {
        s = CONTAINER_OF(l, BinderProcess, bag);
        if (s->pid == pid) {
            attach_map(s, req->map_base, req->map_size, map_fd);
            return s;
        }
    }
    s = (BinderProcess *) calloc(1, sizeof(*s));
    if (!s) {
        if (map_fd >= 0)
            close(map_fd);
        return NULL;
    }
    s->pid = pid;
    s->pidfd = open_pidfd(pid);
    s->uid = req->uid;
    list_init(&s->threads);
    list_init(&s->nodes);
    list_init(&s->refs);
    list_init(&s->audio_bufs);
    list_init(&s->todo);
    list_init(&s->delivered_deaths);
    s->refCount = 1;
    attach_map(s, req->map_base, req->map_size, map_fd);
    list_append(&processes, &s->bag);
    if (pthread_create(&watcher, NULL, process_watcher, s) == 0)
        pthread_detach(watcher);
    return s;
}

static int read_full(int sock, void *dest, size_t span)
{
    unsigned char *p = (unsigned char *) dest;
    while (span) {
        ssize_t n = recv(sock, p, span, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        span -= (size_t) n;
    }
    return 1;
}

static int write_full(int sock, const void *src, size_t span)
{
    const unsigned char *p = (const unsigned char *) src;
    while (span) {
        ssize_t n = send(sock, p, span, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        p += (size_t) n;
        span -= (size_t) n;
    }
    return 1;
}

static int recv_header_fds(int sock, void *hdr, size_t hdr_len, int *fds, uint32_t max_fds, uint32_t *got_fds)
{
    struct msghdr msg;
    struct iovec iov;
    char cbuf[CMSG_SPACE(sizeof(int) * CB_MAX_FDS)];
    unsigned char *p = (unsigned char *) hdr;
    size_t got = 0;
    *got_fds = 0;
    while (got < hdr_len) {
        ssize_t n;
        memset(&msg, 0, sizeof(msg));
        iov.iov_base = p + got;
        iov.iov_len = hdr_len - got;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        if (got == 0) {
            msg.msg_control = cbuf;
            msg.msg_controllen = sizeof(cbuf);
        }
        n = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        if (got == 0) {
            struct cmsghdr *cm;
            for (cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
                    uint32_t count = (uint32_t) ((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                    uint32_t i;
                    int *src = (int *) CMSG_DATA(cm);
                    for (i = 0; i < count; i++) {
                        if (*got_fds < max_fds)
                            fds[(*got_fds)++] = src[i];
                        else
                            close(src[i]);
                    }
                }
            }
        }
        got += (size_t) n;
    }
    return 1;
}

static int send_header_fds(int sock, const void *hdr, size_t hdr_len, const int *fds, uint32_t fd_count)
{
    struct msghdr msg;
    struct iovec iov;
    char cbuf[CMSG_SPACE(sizeof(int) * CB_MAX_FDS)];
    const unsigned char *p = (const unsigned char *) hdr;
    size_t sent = 0;
    while (sent < hdr_len) {
        ssize_t n;
        memset(&msg, 0, sizeof(msg));
        iov.iov_base = (void *) (p + sent);
        iov.iov_len = hdr_len - sent;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        if (sent == 0 && fd_count > 0) {
            struct cmsghdr *cm;
            msg.msg_control = cbuf;
            msg.msg_controllen = CMSG_SPACE(sizeof(int) * fd_count);
            cm = CMSG_FIRSTHDR(&msg);
            cm->cmsg_level = SOL_SOCKET;
            cm->cmsg_type = SCM_RIGHTS;
            cm->cmsg_len = CMSG_LEN(sizeof(int) * fd_count);
            memcpy(CMSG_DATA(cm), fds, sizeof(int) * fd_count);
        }
        n = sendmsg(sock, &msg, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        sent += (size_t) n;
    }
    return 1;
}

static void close_fd_array(int *fds, uint32_t count)
{
    uint32_t i;
    for (i = 0; i < count; i++) {
        if (fds[i] >= 0)
            close(fds[i]);
    }
}

static void *handle_client(void *paramPtr)
{
    int sock = (int) (intptr_t) paramPtr;
    struct cb_request req;
    struct ub_fd fds[CB_MAX_FDS];
    int recv_fds[CB_MAX_FDS];
    uint32_t got_fds = 0;
    struct ucred cred;
    socklen_t cred_len = sizeof(cred);
    BinderProcess *s = NULL;
    BinderThread *thread = NULL;

    if (getsockopt(sock, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0)
        goto closeSock;
    if (!recv_header_fds(sock, &req, sizeof(req), recv_fds, CB_MAX_FDS, &got_fds) || req.kind != CB_HELLO) {
        close_fd_array(recv_fds, got_fds);
        goto closeSock;
    }

    pthread_mutex_lock(&lockObj);
    s = get_process(cred.pid, &req, got_fds > 0 ? recv_fds[0] : -1);
    if (got_fds > 1)
        close_fd_array(recv_fds + 1, got_fds - 1);
    if (s) {
        thread = (BinderThread *) calloc(1, sizeof(*thread));
        if (thread) {
            thread->process = s;
            thread->err = BR_OK;
            thread->err2 = BR_OK;
            list_init(&thread->todo);
            list_append(&s->threads, &thread->bag);
            s->refCount++;
        }
    }
    pthread_mutex_unlock(&lockObj);
    if (!thread)
        goto closeSock;

    while (recv_header_fds(sock, &req, sizeof(req), recv_fds, CB_MAX_FDS, &got_fds)) {
        struct cb_reply response;
        unsigned char *wbuf = NULL;
        unsigned char *pbuf = NULL;
        unsigned char out_buf[1024];
        int out_fds[CB_MAX_FDS];
        uint32_t out_fd_count = 0;
        memset(&response, 0, sizeof(response));
        if (req.fd_count > CB_MAX_FDS || req.write_len > 1024 * 1024 || req.payload_len > 4 * 1024 * 1024) {
            close_fd_array(recv_fds, got_fds);
            break;
        }
        if (req.fd_count && !read_full(sock, fds, req.fd_count * sizeof(fds[0]))) {
            close_fd_array(recv_fds, got_fds);
            break;
        }
        if (req.write_len) {
            wbuf = (unsigned char *) malloc(req.write_len);
            if (!wbuf || !read_full(sock, wbuf, req.write_len)) {
                free(wbuf);
                close_fd_array(recv_fds, got_fds);
                break;
            }
        }
        if (req.payload_len) {
            pbuf = (unsigned char *) malloc(req.payload_len);
            if (!pbuf || !read_full(sock, pbuf, req.payload_len)) {
                free(wbuf);
                free(pbuf);
                close_fd_array(recv_fds, got_fds);
                break;
            }
        }

        pthread_mutex_lock(&lockObj);
        if (s->is_dead) {
            response.retVal = -ESRCH;
        } else if (req.kind == CB_SET_MAP) {
            attach_map(s, req.map_base, req.map_size, got_fds > 0 ? recv_fds[0] : -1);
            if (got_fds > 0)
                recv_fds[0] = -1;
        } else if (req.kind == CB_MAX_THREADS) {
            s->maxVal = req.val;
        } else if (req.kind == CB_SET_CONTEXT_MGR) {
            if (manager) {
                response.retVal = -EBUSY;
            } else {
                manager = new_node(s, 0, 0);
                if (manager) {
                    manager->local_strong = 1;
                    manager->local_weak = 1;
                    manager->has_strong = 1;
                    manager->has_weak = 1;
                } else {
                    response.retVal = -ENOMEM;
                }
            }
        } else if (req.kind == CB_FLUSH) {
            Liste *l;
            for (l = s->threads.nextItem; l != &s->threads; l = l->nextItem) {
                BinderThread *other = CONTAINER_OF(l, BinderThread, bag);
                if (other != thread)
                    other->retCode = 1;
            }
            pthread_cond_broadcast(&wasChanged);
        } else if (req.kind == CB_THREAD_EXIT) {
            release_thread(thread);
        } else if (req.kind == CB_WRITE_READ) {
            uint32_t wcons = 0;
            if (req.write_len > 0)
                response.retVal = writeOut(s, thread, wbuf, req.write_len, &wcons,
                                           pbuf, req.payload_len, fds, recv_fds,
                                           req.fd_count < got_fds ? req.fd_count : got_fds);
            response.write_consumed = wcons;
            if (!response.retVal && req.read_cap > 0)
                response.retVal = readIn(s, thread, req.read_cap, req.val, out_buf,
                                         &response.read_len, out_fds, &out_fd_count);
            response.fd_count = out_fd_count;
        } else {
            response.retVal = -EINVAL;
        }
        pthread_mutex_unlock(&lockObj);

        free(wbuf);
        free(pbuf);
        close_fd_array(recv_fds, got_fds);

        if (!send_header_fds(sock, &response, sizeof(response), out_fds, out_fd_count)) {
            close_fd_array(out_fds, out_fd_count);
            break;
        }
        close_fd_array(out_fds, out_fd_count);
        if (response.read_len && !write_full(sock, out_buf, response.read_len))
            break;
        if (req.kind == CB_THREAD_EXIT)
            break;
    }

    pthread_mutex_lock(&lockObj);
    if (!s->is_dead)
        release_thread(thread);
    free(thread);
    process_released(s);
    pthread_mutex_unlock(&lockObj);

closeSock:
    close(sock);
    return NULL;
}

static void runtime_sock_path(char *out, size_t size)
{
    const char *rt = getenv("ANDROIDPORT_RUNTIME");
    if (!rt || !*rt)
        rt = "/tmp/androidport";
    mkdir(rt, 0700);
    snprintf(out, size, "%s/binder.sock", rt);
}

int main(void)
{
    int server;
    struct sockaddr_un addr;
    char path[108];

    signal(SIGPIPE, SIG_IGN);
    list_init(&processes);
    runtime_sock_path(path, sizeof(path));
    unlink(path);

    server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server < 0)
        return 1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (bind(server, (struct sockaddr *) &addr, sizeof(addr)) != 0)
        return 1;
    chmod(path, 0600);
    if (listen(server, 128) != 0)
        return 1;

    for (;;) {
        int client = accept4(server, NULL, NULL, SOCK_CLOEXEC);
        pthread_t worker;
        if (client < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (pthread_create(&worker, NULL, handle_client, (void *) (intptr_t) client) == 0)
            pthread_detach(worker);
        else
            close(client);
    }
}
