#include "jobs.h"
#include "message.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;

#define POOL_VARIABLE "_MAKE_JOB_PIPE"

static void configure(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) == -1)
        fatal(MSG_POOL, strerror(errno));
}

static bool inherited_pool(struct job_pool *pool)
{
    const char *description = getenv(POOL_VARIABLE);
    if (!description)
        return false;
    char *end;
    errno = 0;
    unsigned long limit = strtoul(description, &end, 10);
    if (limit < 2 || *end != ',')
        return false;
    long reader = strtol(end + 1, &end, 10);
    if (reader <= STDERR_FILENO || reader > INT_MAX || *end != ',')
        return false;
    long writer = strtol(end + 1, &end, 10);
    if (errno || writer <= STDERR_FILENO || writer > INT_MAX || *end || writer == reader)
        return false;
    struct stat input, output;
    if (fstat((int)reader, &input) || fstat((int)writer, &output) ||
        !S_ISFIFO(input.st_mode) || !S_ISFIFO(output.st_mode) ||
        input.st_dev != output.st_dev || input.st_ino != output.st_ino ||
        (fcntl((int)reader, F_GETFL) & O_ACCMODE) != O_RDONLY ||
        (fcntl((int)writer, F_GETFL) & O_ACCMODE) != O_WRONLY)
        return false;
    *pool = (struct job_pool){ (int)reader, (int)writer, limit };
    if (unsetenv(POOL_VARIABLE))
        fatal(MSG_POOL, strerror(errno));
    return true;
}

void close_pool(struct job_pool *pool)
{
    if (pool->reader >= 0) {
        close(pool->reader);
        close(pool->writer);
    }
    *pool = (struct job_pool){ -1, -1, 1 };
}

void open_pool(struct job_pool *pool, unsigned long limit, bool overridden)
{
    bool reuse = inherited_pool(pool);
    if (reuse && (overridden || limit != pool->limit)) {
        close_pool(pool);
        reuse = false;
    }
    if (!reuse) {
        *pool = (struct job_pool){ -1, -1, limit };
        if (limit == 1)
            return;
        int fds[2];
        if (pipe(fds))
            fatal(MSG_POOL, strerror(errno));
        pool->reader = fds[0];
        pool->writer = fds[1];
    }
    configure(pool->reader);
    configure(pool->writer);
    if (reuse)
        return;

    /* A full pipe can reject a token return even after a one-byte read.
       Bound its contents separately from the -j value passed to children. */
    long atomic_size = fpathconf(pool->writer, _PC_PIPE_BUF);
    if (atomic_size < 1)
        atomic_size = _POSIX_PIPE_BUF;
    unsigned long slots = (unsigned long)atomic_size;
    unsigned long remaining = (limit < slots ? limit : slots) - 1;
    const char tokens[_POSIX_PIPE_BUF] = {0};
    while (remaining) {
        size_t count = remaining < sizeof tokens ? remaining : sizeof tokens;
        ssize_t written = write(pool->writer, tokens, count);
        if (written > 0)
            remaining -= (unsigned long)written;
        else if (written == -1 && errno == EAGAIN)
            break;
        else if (written == -1 && errno != EINTR)
            fatal(MSG_POOL, strerror(errno));
    }
}

bool take_token(const struct job_pool *pool)
{
    char token;
    ssize_t n;
    do {
        n = read(pool->reader, &token, 1);
    } while (n < 0 && errno == EINTR);
    if (n == 1)
        return true;
    if (n < 0 && errno == EAGAIN)
        return false;
    fatal(MSG_POOL, strerror(n == 0 ? EPIPE : errno));
}

void return_token(const struct job_pool *pool)
{
    while (write(pool->writer, "", 1) != 1)
        if (errno != EINTR)
            fatal(MSG_POOL, strerror(errno));
}

int spawn_shell(pid_t *pid, const char *path, char *const argv[],
                const struct job_pool *pool, bool recursive)
{
    if (!recursive || pool->reader < 0)
        return posix_spawnp(pid, path, NULL, NULL, argv, environ);

    /* POSIX.1-2024 specifies that dup2 actions with identical descriptors
       clear close-on-exec for the child, leaving the parent's flags intact. */
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error)
        return error;
    error = posix_spawn_file_actions_adddup2(&actions, pool->reader, pool->reader);
    if (!error)
        error = posix_spawn_file_actions_adddup2(&actions, pool->writer, pool->writer);

    if (!error) {
        char description[sizeof(POOL_VARIABLE) + 3 * sizeof(unsigned long) * CHAR_BIT + 4];
        snprintf(description, sizeof description, POOL_VARIABLE "=%lu,%d,%d",
                 pool->limit, pool->reader, pool->writer);
        size_t count = 0;
        while (environ[count])
            ++count;
        char **env = calloc(count + 2, sizeof *env);
        if (!env)
            fatal(MSG_MEMORY);
        env[0] = description;
        memcpy(env + 1, environ, count * sizeof *env);
        error = posix_spawnp(pid, path, &actions, NULL, argv, env);
        free(env);
    }
    posix_spawn_file_actions_destroy(&actions);
    return error;
}
