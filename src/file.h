#ifndef MAKE_FILE_H
#define MAKE_FILE_H

#include <sys/stat.h>
#include <wchar.h>

struct file_stamp {
    bool exists;
    struct timespec modified;
    mode_t mode;
};

/* Unlike file_stamp, this treats archive parentheses literally. */
struct file_stamp pathname_stamp(const wchar_t *path);
struct file_stamp file_stamp(const wchar_t *name);
/* Report a stamp already obtained, or perform a traced lookup. */
void trace_stamp(unsigned indent, const wchar_t *name, struct file_stamp stamp);
struct file_stamp probe_file(const wchar_t *name, unsigned indent);
bool later(struct timespec a, struct timespec b);
bool remove_target(const wchar_t *name);
bool touch_target(const wchar_t *name);

#endif
