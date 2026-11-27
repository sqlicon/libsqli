#define _POSIX_C_SOURCE 200809L
#include "sqli_internal.h"
#include "sqli_log.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>

typedef struct {
    sqli_conn_t *conn;
    bool in_use;
} sqli_pool_slot;

static bool is_socket_alive(int fd)
{
    if (fd < 0)
        return false;
    char buf;
    ssize_t r = recv(fd, &buf, 1, MSG_PEEK | MSG_DONTWAIT);
    if (r == 0) {
        /* Socket closed by peer (EOF) */
        return false;
    }
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            /* Socket is healthy and open, no pending data */
            return true;
        }
        return false;
    }
    return true;
}

struct sqli_pool {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool shutting_down;
    size_t size;
    sqli_pool_slot *slots;
    sqli_connect_params params;
};

static void free_pool_params(sqli_pool_t *pool)
{
    if (pool == NULL)
        return;
    free((void *)pool->params.server);
    free((void *)pool->params.hostname);
    free((void *)pool->params.service);
    free((void *)pool->params.database);
    free((void *)pool->params.username);
    if (pool->params.password != NULL) {
        memset((void *)pool->params.password, 0, strlen(pool->params.password));
        free((void *)pool->params.password);
    }
    free((void *)pool->params.client_locale);
    free((void *)pool->params.db_locale);
    free((void *)pool->params.ssl_ca_file);
    memset(&pool->params, 0, sizeof(pool->params));
}

static char *dup_nullable(const char *s)
{
    if (s == NULL)
        return NULL;
    size_t n = strlen(s);
    char *d = malloc(n + 1);
    if (d == NULL)
        return NULL;
    memcpy(d, s, n + 1);
    return d;
}

static sqli_status copy_pool_params(sqli_pool_t *pool, const sqli_connect_params *in)
{
    memset(&pool->params, 0, sizeof(pool->params));
    pool->params.server = dup_nullable(in->server);
    pool->params.hostname = dup_nullable(in->hostname);
    pool->params.service = dup_nullable(in->service);
    pool->params.database = dup_nullable(in->database);
    pool->params.username = dup_nullable(in->username);
    pool->params.password = dup_nullable(in->password);
    pool->params.client_locale = dup_nullable(in->client_locale);
    pool->params.db_locale = dup_nullable(in->db_locale);
    pool->params.ssl_ca_file = dup_nullable(in->ssl_ca_file);
    pool->params.ssl_enable = in->ssl_enable;
    pool->params.ssl_verify_peer = in->ssl_verify_peer;

    if ((in->server != NULL && pool->params.server == NULL) ||
        (in->hostname != NULL && pool->params.hostname == NULL) ||
        (in->service != NULL && pool->params.service == NULL) ||
        (in->database != NULL && pool->params.database == NULL) ||
        (in->username != NULL && pool->params.username == NULL) ||
        (in->password != NULL && pool->params.password == NULL) ||
        (in->client_locale != NULL && pool->params.client_locale == NULL) ||
        (in->db_locale != NULL && pool->params.db_locale == NULL) ||
        (in->ssl_ca_file != NULL && pool->params.ssl_ca_file == NULL)) {
        free_pool_params(pool);
        return SQLI_ALLOC_FAIL;
    }

    return SQLI_OK;
}

static sqli_status ensure_slot_connected(sqli_pool_t *pool, size_t idx)
{
    if (pool == NULL || idx >= pool->size)
        return SQLI_INVALID_STATE;

    sqli_pool_slot *slot = &pool->slots[idx];
    if (slot->conn != NULL &&
        !(atomic_load(&slot->conn->lifecycle) & SQLI_CONN_DISCARDED) &&
        slot->conn->state == SQLI_CONN_READY &&
        slot->conn->socket_fd >= 0) {
        return SQLI_OK;
    }

    if (slot->conn != NULL) {
        sqli_close(slot->conn);
        sqli_destroy(slot->conn);
        slot->conn = NULL;
    }

    sqli_conn_t *conn = NULL;
    sqli_status rc = sqli_create(&conn);
    if (rc != SQLI_OK) {
        sqli_log(SQLI_LOG_ERROR, "pool reconnect: allocation failed for slot %zu (status=%d)",
                 idx, (int)rc);
        return rc;
    }

    rc = sqli_connect(conn, &pool->params);
    if (rc != SQLI_OK) {
        sqli_log(SQLI_LOG_ERROR, "pool reconnect: slot=%zu status=%d: %s",
                 idx, (int)rc, sqli_error(conn));
        sqli_destroy(conn);
        return rc;
    }

    slot->conn = conn;
    return SQLI_OK;
}

static ssize_t find_available_slot_locked(sqli_pool_t *pool)
{
    for (size_t i = 0; i < pool->size; i++) {
        if (pool->slots[i].in_use)
            continue;
        return (ssize_t)i;
    }
    return -1;
}

static sqli_status failed_pool_creation(sqli_pool_t **out, sqli_pool_t *pool,
                                        sqli_status creation_status)
{
    sqli_status cleanup_status = sqli_pool_destroy(pool);
    if (cleanup_status != SQLI_OK) {
        *out = pool; /* Keep failed cleanup reachable for an explicit retry. */
        return cleanup_status;
    }
    return creation_status;
}

sqli_status sqli_pool_create(sqli_pool_t **pool,
                             const sqli_connect_params *params,
                             size_t pool_size)
{
    if (pool == NULL || params == NULL || pool_size == 0)
        return SQLI_INVALID_STATE;
    *pool = NULL;

    sqli_pool_t *p = calloc(1, sizeof(*p));
    if (p == NULL)
        return SQLI_ALLOC_FAIL;

    p->size = pool_size;
    p->slots = calloc(pool_size, sizeof(*p->slots));
    if (p->slots == NULL) {
        free(p);
        return SQLI_ALLOC_FAIL;
    }

    if (pthread_mutex_init(&p->mu, NULL) != 0 ||
        pthread_cond_init(&p->cv, NULL) != 0) {
        free(p->slots);
        free(p);
        return SQLI_ERR;
    }

    sqli_status rc = copy_pool_params(p, params);
    if (rc != SQLI_OK) {
        pthread_cond_destroy(&p->cv);
        pthread_mutex_destroy(&p->mu);
        free(p->slots);
        free(p);
        return rc;
    }

    for (size_t i = 0; i < pool_size; i++) {
        sqli_conn_t *conn = NULL;
        rc = sqli_create(&conn);
        if (rc != SQLI_OK)
            return failed_pool_creation(pool, p, rc);
        rc = sqli_connect(conn, &p->params);
        if (rc != SQLI_OK) {
            sqli_destroy(conn);
            return failed_pool_creation(pool, p, rc);
        }
        atomic_fetch_or(&conn->lifecycle, SQLI_CONN_RELEASED);
        p->slots[i].conn = conn;
    }

    *pool = p;
    return SQLI_OK;
}

sqli_status sqli_pool_acquire(sqli_pool_t *pool, sqli_conn_t **conn)
{
    return sqli_pool_acquire_timeout(pool, conn, UINT32_MAX);
}

sqli_status sqli_pool_try_acquire(sqli_pool_t *pool, sqli_conn_t **conn)
{
    return sqli_pool_acquire_timeout(pool, conn, 0);
}

sqli_status sqli_pool_acquire_timeout(sqli_pool_t *pool, sqli_conn_t **conn,
                                      uint32_t timeout_ms)
{
    if (pool == NULL || conn == NULL)
        return SQLI_INVALID_STATE;
    *conn = NULL;

    if (pthread_mutex_lock(&pool->mu) != 0)
        return SQLI_ERR;

    struct timespec abs_deadline;
    bool use_timeout = (timeout_ms != UINT32_MAX);
    if (use_timeout && timeout_ms > 0) {
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        uint64_t nsec = (uint64_t)now.tv_nsec + ((uint64_t)(timeout_ms % 1000u) * 1000000ull);
        abs_deadline.tv_sec = now.tv_sec + (time_t)(timeout_ms / 1000u) + (time_t)(nsec / 1000000000ull);
        abs_deadline.tv_nsec = (long)(nsec % 1000000000ull);
    }

    while (!pool->shutting_down) {
        ssize_t idx = find_available_slot_locked(pool);
        if (idx >= 0) {
            sqli_pool_slot *slot = &pool->slots[idx];
            slot->in_use = true;

            if (slot->conn != NULL &&
                !(atomic_load(&slot->conn->lifecycle) & SQLI_CONN_DISCARDED) &&
                slot->conn->state == SQLI_CONN_READY &&
                slot->conn->socket_fd >= 0) {
                if (is_socket_alive(slot->conn->socket_fd)) {
                    atomic_fetch_and(&slot->conn->lifecycle, ~(unsigned)SQLI_CONN_RELEASED);
                    *conn = slot->conn;
                    pthread_mutex_unlock(&pool->mu);
                    return SQLI_OK;
                } else {
                    sqli_close(slot->conn);
                    sqli_destroy(slot->conn);
                    slot->conn = NULL;
                }
            }

            pthread_mutex_unlock(&pool->mu);
            sqli_status rc = ensure_slot_connected(pool, (size_t)idx);
            if (pthread_mutex_lock(&pool->mu) != 0)
                return SQLI_ERR;

            if (pool->shutting_down) {
                if (rc == SQLI_OK) {
                    sqli_close(pool->slots[idx].conn);
                    sqli_destroy(pool->slots[idx].conn);
                    pool->slots[idx].conn = NULL;
                }
                pool->slots[idx].in_use = false;
                break;
            }

            if (rc == SQLI_OK) {
                *conn = pool->slots[idx].conn;
                pthread_mutex_unlock(&pool->mu);
                return SQLI_OK;
            }

            pool->slots[idx].in_use = false;
            pthread_cond_signal(&pool->cv);
            pthread_mutex_unlock(&pool->mu);
            return rc;
        }

        if (!use_timeout) {
            pthread_cond_wait(&pool->cv, &pool->mu);
            continue;
        }
        if (timeout_ms == 0) {
            pthread_mutex_unlock(&pool->mu);
            return SQLI_TIMEOUT;
        }

        int wrc = pthread_cond_timedwait(&pool->cv, &pool->mu, &abs_deadline);
        if (wrc == ETIMEDOUT) {
            pthread_mutex_unlock(&pool->mu);
            return SQLI_TIMEOUT;
        }
    }

    pthread_mutex_unlock(&pool->mu);
    return SQLI_INVALID_STATE;
}

sqli_status sqli_pool_release(sqli_pool_t *pool, sqli_conn_t *conn)
{
    if (pool == NULL || conn == NULL)
        return SQLI_INVALID_STATE;
    if (pthread_mutex_lock(&pool->mu) != 0)
        return SQLI_ERR;

    for (size_t i = 0; i < pool->size; i++) {
        if (pool->slots[i].conn == conn) {
            unsigned expected = atomic_load(&conn->lifecycle);
            if (!pool->slots[i].in_use || (expected & SQLI_CONN_PINNED) ||
                !atomic_compare_exchange_strong(&conn->lifecycle, &expected,
                                                expected | SQLI_CONN_RELEASED)) {
                pthread_mutex_unlock(&pool->mu);
                return SQLI_INVALID_STATE;
            }
            if (expected & SQLI_CONN_DISCARDED) {
                sqli_status cleanup_status = sqli_conn_discard(conn);
                if (cleanup_status != SQLI_OK) {
                    atomic_fetch_and(&conn->lifecycle, ~(unsigned)SQLI_CONN_RELEASED);
                    pthread_mutex_unlock(&pool->mu);
                    return cleanup_status; /* Caller retains the lease for retry. */
                }
            }
            pool->slots[i].in_use = false;
            pthread_cond_signal(&pool->cv);
            pthread_mutex_unlock(&pool->mu);
            return SQLI_OK;
        }
    }

    pthread_mutex_unlock(&pool->mu);
    return SQLI_INVALID_STATE;
}

sqli_status sqli_pool_destroy(sqli_pool_t *pool)
{
    if (pool == NULL)
        return SQLI_OK;

    if (pthread_mutex_lock(&pool->mu) != 0)
        return SQLI_ERR;
    for (size_t i = 0; i < pool->size; i++) {
        if (pool->slots[i].in_use) {
            pthread_mutex_unlock(&pool->mu);
            return SQLI_INVALID_STATE;
        }
    }
    pool->shutting_down = true;
    pthread_cond_broadcast(&pool->cv);
    pthread_mutex_unlock(&pool->mu);

    if (pool->slots != NULL) {
        for (size_t i = 0; i < pool->size; i++) {
            if (pool->slots[i].conn != NULL) {
                sqli_status status = sqli_conn_discard(pool->slots[i].conn);
                if (status != SQLI_OK)
                    return status; /* Pool stays shut down; retry destruction. */
                sqli_close(pool->slots[i].conn);
                sqli_destroy(pool->slots[i].conn);
                pool->slots[i].conn = NULL;
            }
            pool->slots[i].in_use = false;
        }
        free(pool->slots);
    }

    free_pool_params(pool);
    pthread_cond_destroy(&pool->cv);
    pthread_mutex_destroy(&pool->mu);
    free(pool);
    return SQLI_OK;
}
