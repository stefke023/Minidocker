#ifndef MACROS_H
#define MACROS_H

#define errP(err) do { \
    perror(err);\
    exit(EXIT_FAILURE); \
} while (0)

#define die(err) do { \
    fprintf(stderr, "%s", err); \
    exit(EXIT_FAILURE); \
} while(0)

#endif