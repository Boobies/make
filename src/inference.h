#ifndef MAKE_INFERENCE_H
#define MAKE_INFERENCE_H

#include "make.h"
#include "file.h"

#define INFERENCE_LIMIT 16u

struct inference {
    const struct rule *rule;
    struct words prerequisites;
    wchar_t *stem;
    bool cycle, limited;
};

struct inference find_inference(const struct make *make, const struct target *target,
                                unsigned depth, unsigned indent, struct file_stamp before);
void free_inference(struct inference *result);

#endif
