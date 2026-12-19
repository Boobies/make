#include "file.h"
#include "message.h"
#include "text.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdckdint.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

bool later(struct timespec a, struct timespec b)
{
    return a.tv_sec > b.tv_sec || (a.tv_sec == b.tv_sec && a.tv_nsec > b.tv_nsec);
}

static bool missing(int error)
{
    return error == ENOENT || error == ENOTDIR;
}

static intmax_t archive_number(const char *text, size_t width, const char *path)
{
    char field[32];
    memcpy(field, text, width);
    field[width] = '\0';
    char *end;
    errno = 0;
    intmax_t value = strtoimax(field, &end, 10);
    if (end == field || errno)
        fatal(MSG_BAD_ARCHIVE, path);
    while (*end == ' ')
        ++end;
    if (*end)
        fatal(MSG_BAD_ARCHIVE, path);
    return value;
}

static void read_at(FILE *file, off_t offset, char *out, size_t length, const char *path)
{
    if (fseeko(file, offset, SEEK_SET) || fread(out, 1, length, file) != length)
        fatal(MSG_BAD_ARCHIVE, path);
}

/* Both the BSD extended name and the System V string table can exceed the
   16-byte header field. Compare only the bytes needed for this member. */
static bool long_name_matches(FILE *file, off_t offset, off_t available,
                              const char *member, bool string_table, const char *path)
{
    size_t length = strlen(member);
    if ((uintmax_t)available < length)
        return false;
    char *name = malloc(length + 1);
    if (!name)
        fatal(MSG_MEMORY);
    read_at(file, offset, name, length, path);
    bool match = memcmp(name, member, length) == 0;
    free(name);
    if (match && (uintmax_t)available > length) {
        char end;
        read_at(file, offset + (off_t)length, &end, 1, path);
        match = end == '\0' || (string_table && (end == '/' || end == '\n'));
    }
    return match;
}

/* Return the offset of the member's date field, or -1 if it is absent. */
static off_t archive_member(FILE *file, const char *path, const char *member,
                            struct file_stamp *stamp)
{
    struct stat st;
    if (fstat(fileno(file), &st))
        fatal(MSG_PATH_ERROR, path, strerror(errno));
    char magic[8];
    read_at(file, 0, magic, sizeof magic, path);
    if (memcmp(magic, "!<arch>\n", sizeof magic))
        fatal(MSG_BAD_ARCHIVE, path);
    off_t strings = 0, strings_length = 0;
    for (off_t offset = 8; offset < st.st_size; ) {
        char header[60];
        read_at(file, offset, header, sizeof header, path);
        if (header[58] != (char)0x60 || header[59] != '\n')
            fatal(MSG_BAD_ARCHIVE, path);
        off_t data = offset + (off_t)sizeof header;
        intmax_t size = archive_number(header + 48, 10, path);
        if (size < 0 || size > st.st_size - data)
            fatal(MSG_BAD_ARCHIVE, path);
        char name[17];
        memcpy(name, header, 16);
        size_t length = 16;
        while (length && name[length - 1] == ' ')
            --length;
        name[length] = '\0';
        bool match = false;
        if (!strcmp(name, "//")) {
            strings = data;
            strings_length = (off_t)size;
        } else if (name[0] == '/' && name[1] >= '0' && name[1] <= '9') {
            intmax_t index = archive_number(name + 1, length - 1, path);
            if (index < 0 || index >= strings_length)
                fatal(MSG_BAD_ARCHIVE, path);
            match = long_name_matches(file, strings + (off_t)index, strings_length - (off_t)index,
                                      member, true, path);
        } else if (!strncmp(name, "#1/", 3)) {
            intmax_t bytes = archive_number(name + 3, length - 3, path);
            if (bytes <= 0 || bytes > size)
                fatal(MSG_BAD_ARCHIVE, path);
            match = long_name_matches(file, data, (off_t)bytes, member, false, path);
        } else {
            if (length && name[length - 1] == '/')
                name[--length] = '\0';
            match = !strcmp(name, member);
        }
        if (match) {
            intmax_t date = archive_number(header + 16, 12, path);
            if (ckd_add(&stamp->modified.tv_sec, date, 0))
                fatal(MSG_BAD_ARCHIVE, path);
            stamp->mode = st.st_mode;
            stamp->exists = true;
            return offset + 16;
        }
        offset = data + (off_t)size;
        if (size % 2 && offset < st.st_size)
            ++offset;
    }
    return -1;
}

static char *split_member(char *path)
{
    char *member = strchr(path, '(');
    if (member && strlen(member) >= 5 && !strcmp(path + strlen(path) - 3, ".o)")) {
        *member++ = '\0';
        member[strlen(member) - 1] = '\0';
        char *slash = strrchr(member, '/');
        return slash ? slash + 1 : member;
    }
    return NULL;
}

static struct file_stamp stat_path(const char *path)
{
    struct stat st;
    if (!stat(path, &st))
        return (struct file_stamp){ true, st.st_mtim, st.st_mode };
    if (!missing(errno))
        fatal(MSG_PATH_ERROR, path, strerror(errno));
    return (struct file_stamp){0};
}

struct file_stamp pathname_stamp(const wchar_t *path)
{
    char *bytes = to_locale(path);
    struct file_stamp result = stat_path(bytes);
    free(bytes);
    return result;
}

struct file_stamp file_stamp(const wchar_t *name)
{
    struct file_stamp result = {0};
    char *path = to_locale(name);
    char *member = split_member(path);
    if (member) {
        FILE *file = fopen(path, "rb");
        if (file) {
            archive_member(file, path, member, &result);
            fclose(file);
        } else if (!missing(errno)) {
            fatal(MSG_PATH_ERROR, path, strerror(errno));
        }
    } else {
        result = stat_path(path);
    }
    free(path);
    return result;
}

void trace_stamp(unsigned indent, const wchar_t *name, struct file_stamp stamp)
{
    if (!tracing())
        return;
    if (!stamp.exists) {
        trace(indent, TRACE_MISSING, name);
        return;
    }
    int saved = errno;
    struct tm utc;
    char date[48];
    struct timespec t = stamp.modified;
    if (gmtime_r(&t.tv_sec, &utc) && strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &utc))
        trace(indent, TRACE_STAMP, name, date, (long)t.tv_nsec);
    else
        trace(indent, TRACE_EPOCH, name, (intmax_t)t.tv_sec, (long)t.tv_nsec);
    errno = saved;
}

struct file_stamp probe_file(const wchar_t *name, unsigned indent)
{
    struct file_stamp stamp = file_stamp(name);
    trace_stamp(indent, name, stamp);
    return stamp;
}

bool touch_target(const wchar_t *name)
{
    char *path = to_locale(name);
    char *member = split_member(path);
    int error = 0;
    if (member) {
        FILE *file = fopen(path, "r+b");
        if (!file) {
            error = errno;
        } else {
            struct file_stamp stamp = {0};
            off_t offset = archive_member(file, path, member, &stamp);
            if (offset == -1) {
                error = ENOENT;
            } else {
                char date[32];
                int n = snprintf(date, sizeof date, "%-12jd", (intmax_t)time(NULL));
                if (n != 12)
                    error = EOVERFLOW;
                else if (fseeko(file, offset, SEEK_SET) || fwrite(date, 1, 12, file) != 12)
                    error = errno;
            }
            if (fclose(file) && !error)
                error = errno;
        }
    } else if (utimensat(AT_FDCWD, path, NULL, 0)) {
        error = errno;
        if (error == ENOENT) {
            int fd = open(path, O_WRONLY | O_CREAT, 0666);
            if (fd < 0)
                error = errno;
            else {
                error = futimens(fd, NULL) ? errno : 0;
                if (close(fd) && !error)
                    error = errno;
            }
        }
    }
    if (error)
        diagnose(MSG_PATH_ERROR, path, strerror(error));
    free(path);
    return !error;
}

static bool remove_member(char *archive, char *member, const wchar_t *target)
{
    char *args[] = { "ar", "-d", "--", archive, member, NULL };
    pid_t pid;
    int error = posix_spawnp(&pid, "ar", NULL, NULL, args, environ);
    if (error) {
        diagnose(MSG_PATH_ERROR, "ar", strerror(error));
        return false;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR)
            continue;
        diagnose(MSG_PATH_ERROR, "ar", strerror(errno));
        return false;
    }
    if (WIFSIGNALED(status))
        diagnose(MSG_COMMAND_SIGNAL, target, WTERMSIG(status));
    else if (WEXITSTATUS(status))
        diagnose(MSG_COMMAND_STATUS, target, WEXITSTATUS(status));
    else
        return true;
    return false;
}

bool remove_target(const wchar_t *name)
{
    char *path = to_locale(name);
    char *member = split_member(path);
    bool removed;
    if (member) {
        removed = remove_member(path, member, name);
    } else {
        removed = unlink(path) == 0;
        if (!removed && errno != ENOENT)
            diagnose(MSG_PATH_ERROR, path, strerror(errno));
    }
    free(path);
    return removed;
}
