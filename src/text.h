#ifndef MAKE_TEXT_H
#define MAKE_TEXT_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

struct buffer {
    wchar_t *data;
    size_t length;
    size_t capacity;
};

struct pattern {
    wchar_t *text;  /* Decoded name. */
    size_t slot;  /* Index of the first unquoted percent in text, or SIZE_MAX. */
    wchar_t *spelling;  /* Original quotation for -p, when different. */
};

struct words {
    wchar_t **items;
    size_t count;
    size_t capacity;
};

void *grow_array(void *old, size_t *capacity, size_t count, size_t width);
wchar_t *copy_text(const wchar_t *text, size_t length);
wchar_t *from_locale(const char *text);
char *to_locale(const wchar_t *text);
void append_text(struct buffer *buffer, const wchar_t *text, size_t length);
void append_string(struct buffer *buffer, const wchar_t *text);
void append_char(struct buffer *buffer, wchar_t ch);
/* Transfer ownership, returning an allocated string even if the buffer is empty. */
wchar_t *take_text(struct buffer *buffer);

/* Replace escaped newlines and following whitespace outside recipes. */
void fold_continuations(wchar_t *line);

/* Consume a character of expanded rule text, returning zero for a quote delimiter. */
wchar_t path_character(const wchar_t **cursor, bool *quoted);
void append_pattern(struct buffer *output, struct pattern word);

/* Transfer ownership of one allocated pathname or word. */
void push_word(struct words *words, wchar_t *owned);
void add_word(struct words *words, const wchar_t *text);
void free_words(struct words *words);
bool contains_word(const struct words *words, const wchar_t *text);
const wchar_t *skip_blanks(const wchar_t *text);

enum name_kind { NAME_MACRO, NAME_SUFFIX, NAME_PATHNAME };
bool valid_name(const wchar_t *text, enum name_kind kind);

#endif
