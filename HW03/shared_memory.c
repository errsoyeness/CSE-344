#include "shared_memory.h"

// Macro creating thread-safe shared system locks dynamically
static void init_ps_mutex(pthread_mutex_t *m) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    // Explicit attribute enabling multi-process sharing reliably
    pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    if (pthread_mutex_init(m, &attr) != 0) {
        perror("pthread_mutex_init");
        exit(EXIT_FAILURE);
    }
    pthread_mutexattr_destroy(&attr);
}

// Macro constructing thread-safe conditional variables dynamically
static void init_ps_cond(pthread_cond_t *c) {
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    // Explicit condition enabling signals penetrating isolated processes completely
    pthread_condattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    if (pthread_cond_init(c, &attr) != 0) {
        perror("pthread_cond_init");
        exit(EXIT_FAILURE);
    }
    pthread_condattr_destroy(&attr);
}

// Central function establishing POSIX shared memory bounds locally
SysState *shm_create(size_t *out_size) {
    size_t sz = sizeof(SysState);

    // Obliterate zombie objects protecting subsequent launches basically
    shm_unlink(SHM_NAME);

    // Initialize mapping interface utilizing specific names
    int fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (fd < 0) {
        perror("shm_open");
        return NULL;
    }
    
    // Stretch virtual boundaries accommodating system sizes
    if (ftruncate(fd, (off_t)sz) < 0) {
        perror("ftruncate");
        close(fd);
        return NULL;
    }
    
    // Complete binding applying proper memory flags directly
    SysState *st = (SysState *)mmap(NULL, sz,
                                     PROT_READ | PROT_WRITE,
                                     MAP_SHARED, fd, 0);
    if (st == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return NULL;
    }
    
    close(fd);
    memset(st, 0, sz);
    *out_size = sz;
    return st;
}

// Clear objects fundamentally preventing systemic leaks totally
void shm_destroy(SysState *st, size_t sz) {
    pthread_mutex_destroy(&st->rr_mtx);
    pthread_mutex_destroy(&st->stat_mtx);
    pthread_mutex_destroy(&st->sys_mtx);
    pthread_cond_destroy(&st->sys_cv);
    pthread_cond_destroy(&st->admit_cv);

    for (int i = 0; i < st->cfg.num_floors; i++) {
        pthread_mutex_destroy(&st->floors[i].mtx);
        pthread_cond_destroy(&st->floors[i].cv);
    }
    for (int i = 0; i < st->num_words; i++) {
        pthread_mutex_destroy(&st->words[i].mtx);
    }

    // Eliminate elevator systems securely
    pthread_mutex_destroy(&st->deliv.mtx);
    pthread_cond_destroy(&st->deliv.req_cv);
    pthread_cond_destroy(&st->deliv.note_cv);

    pthread_mutex_destroy(&st->repos.mtx);
    pthread_cond_destroy(&st->repos.req_cv);
    pthread_cond_destroy(&st->repos.note_cv);

    munmap(st, sz);
    shm_unlink(SHM_NAME);
}

// Boot mechanisms completely validating structure hierarchies automatically
void shm_init_sync(SysState *st) {
    init_ps_mutex(&st->rr_mtx);
    init_ps_mutex(&st->stat_mtx);
    init_ps_mutex(&st->sys_mtx);
    init_ps_cond(&st->sys_cv);
    init_ps_cond(&st->admit_cv);

    for (int i = 0; i < st->cfg.num_floors; i++) {
        init_ps_mutex(&st->floors[i].mtx);
        init_ps_cond(&st->floors[i].cv);
    }
    for (int i = 0; i < st->num_words; i++) {
        init_ps_mutex(&st->words[i].mtx);
    }

    init_ps_mutex(&st->deliv.mtx);
    init_ps_cond(&st->deliv.req_cv);
    init_ps_cond(&st->deliv.note_cv);
    st->deliv.capacity = st->cfg.deliv_cap;
    st->deliv.direction = DIR_IDLE;

    init_ps_mutex(&st->repos.mtx);
    init_ps_cond(&st->repos.req_cv);
    init_ps_cond(&st->repos.note_cv);
    st->repos.capacity = st->cfg.repos_cap;
    st->repos.direction = DIR_IDLE;
}
