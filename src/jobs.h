#ifndef MAKE_JOBS_H
#define MAKE_JOBS_H

#include <spawn.h>

struct job_pool {
    int reader;
    int writer;
    unsigned long limit;
};

void open_pool(struct job_pool *pool, unsigned long limit, bool overridden);
void close_pool(struct job_pool *pool);
bool take_token(const struct job_pool *pool);
void return_token(const struct job_pool *pool);
int spawn_shell(pid_t *pid, const char *path, char *const argv[],
                const struct job_pool *pool, bool recursive);

#endif
