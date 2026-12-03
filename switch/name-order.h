#ifndef IZ_CHEESE_NAME_ORDER_H
#define IZ_CHEESE_NAME_ORDER_H

#include <stdbool.h>

/* The launcher's qsort may reuse x28 while executing our comparator. IZA
 * callbacks must compare these ASCII names without calling SDK imports. */
static inline int compare_file_names(const char *left, const char *right, bool ignore_case) {
    for (;;) {
        unsigned char a = (unsigned char)*left++;
        unsigned char b = (unsigned char)*right++;
        if (ignore_case) {
            if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
            if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        }
        if (a != b || !a) return (int)a - (int)b;
    }
}

#endif
