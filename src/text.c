#include "text.h"
#include "message.h"

#include <stdckdint.h>
#include <stdint.h>
#include <stdlib.h>
#include <wctype.h>

void *grow_array(void *old, size_t *capacity, size_t count, size_t width)
{
    if (count <= *capacity)
        return old;
    size_t limit = SIZE_MAX / width;
    if (count > limit)
        fatal(MSG_MEMORY);
    size_t size = *capacity ? *capacity : 8;
    if (size > limit)
        size = count;
    while (size < count) {
        if (size > limit / 2) {
            size = count;
            break;
        }
        size *= 2;
    }
    void *array = realloc(old, size * width);
    if (!array)
        fatal(MSG_MEMORY);
    *capacity = size;
    return array;
}

wchar_t *copy_text(const wchar_t *text, size_t length)
{
    size_t bytes;
    if (length == SIZE_MAX || ckd_mul(&bytes, length + 1, sizeof(wchar_t)))
        fatal(MSG_MEMORY);
    wchar_t *copy = malloc(bytes);
    if (!copy)
        fatal(MSG_MEMORY);
    wmemcpy(copy, text, length);
    copy[length] = L'\0';
    return copy;
}

wchar_t *from_locale(const char *text)
{
    const char *input = text;
    mbstate_t state = {0};
    size_t length = mbsrtowcs(NULL, &input, 0, &state);
    if (length == (size_t)-1)
        fatal(MSG_ENCODING);
    size_t capacity = 0;
    wchar_t *out = grow_array(NULL, &capacity, length + 1, sizeof *out);
    state = (mbstate_t){0};
    input = text;
    if (mbsrtowcs(out, &input, length + 1, &state) == (size_t)-1)
        fatal(MSG_ENCODING);
    return out;
}

char *to_locale(const wchar_t *text)
{
    const wchar_t *input = text;
    mbstate_t state = {0};
    size_t length = wcsrtombs(NULL, &input, 0, &state);
    if (length == (size_t)-1)
        fatal(MSG_ENCODING);
    size_t capacity = 0;
    char *out = grow_array(NULL, &capacity, length + 1, sizeof *out);
    state = (mbstate_t){0};
    input = text;
    if (wcsrtombs(out, &input, length + 1, &state) == (size_t)-1)
        fatal(MSG_ENCODING);
    return out;
}

void append_text(struct buffer *buffer, const wchar_t *text, size_t length)
{
    size_t end;
    if (ckd_add(&end, buffer->length, length) || end == SIZE_MAX)
        fatal(MSG_MEMORY);
    buffer->data = grow_array(buffer->data, &buffer->capacity, end + 1,
                              sizeof *buffer->data);
    wmemcpy(buffer->data + buffer->length, text, length);
    buffer->data[end] = L'\0';
    buffer->length = end;
}

void append_string(struct buffer *buffer, const wchar_t *text)
{
    append_text(buffer, text, wcslen(text));
}

void append_char(struct buffer *buffer, wchar_t ch)
{
    append_text(buffer, &ch, 1);
}

wchar_t *take_text(struct buffer *buffer)
{
    wchar_t *value = buffer->data;
    *buffer = (struct buffer){0};
    return value ? value : copy_text(L"", 0);
}

void fold_continuations(wchar_t *line)
{
    wchar_t *out = line;
    const wchar_t *p = line;
    while (*p) {
        if (p[0] == L'\\' && p[1] == L'\n') {
            p += 2;
            while (*p != L'\n' && iswspace((wint_t)*p))
                ++p;
            *out++ = L' ';
        } else {
            *out++ = *p++;
        }
    }
    *out = L'\0';
}

wchar_t path_character(const wchar_t **cursor, bool *quoted)
{
    wchar_t ch = *(*cursor)++;
    if (ch == L'"') {
        *quoted = !*quoted;
        return L'\0';
    }
    if (*quoted && ch == L'\\' && (**cursor == L'"' || **cursor == L'\\'))
        return *(*cursor)++;
    return ch;
}

/* Make will expand a printed rule again. Protect an exposed # from
   starting a comment and double literal dollars even inside quotes. */
void append_pattern(struct buffer *output, struct pattern word)
{
    const wchar_t *p = word.spelling ? word.spelling : word.text;
    const wchar_t *start = p;
    bool quoted = false;
    while (*p) {
        wchar_t ch = path_character(&p, &quoted);
        if (ch == L'$' || (ch == L'#' && !quoted)) {
            append_text(output, start, (size_t)(p - start - 1));
            append_string(output, ch == L'$' ? L"$$" : L"\"#\"");
            start = p;
        }
    }
    append_text(output, start, (size_t)(p - start));
}

void push_word(struct words *words, wchar_t *owned)
{
    words->items = grow_array(words->items, &words->capacity, words->count + 1,
                              sizeof *words->items);
    words->items[words->count++] = owned;
}

void add_word(struct words *words, const wchar_t *text)
{
    push_word(words, copy_text(text, wcslen(text)));
}

const wchar_t *skip_blanks(const wchar_t *text)
{
    while (iswblank((wint_t)*text))
        ++text;
    return text;
}

bool contains_word(const struct words *words, const wchar_t *text)
{
    for (size_t i = 0; i < words->count; ++i)
        if (wcscmp(words->items[i], text) == 0)
            return true;
    return false;
}

void free_words(struct words *words)
{
    for (size_t i = 0; i < words->count; ++i)
        free(words->items[i]);
    free(words->items);
    *words = (struct words){0};
}

bool valid_name(const wchar_t *text, enum name_kind kind)
{
    static const wchar_t alphabet[] =
        L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";
    static const wchar_t *const extra[] = {
        [NAME_MACRO] = L"",
        [NAME_SUFFIX] = L"",
        [NAME_PATHNAME] = L"/ \t\"#%"
    };
    if (!*text)
        return false;
    for (; *text; ++text)
        if (!wcschr(alphabet, *text) && !wcschr(extra[kind], *text))
            return false;
    return true;
}
