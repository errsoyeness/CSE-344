#ifndef UTILS_H
#define UTILS_H

// Include the common definitions
#include "common.h"

// Parse command line arguments
int  parse_args(int argc, char **argv, Config *cfg);
// Read output file into words array
int  read_input(const char *path, Word *words, int *count);
// Write output file with sorted words
int  write_output(const char *path, Word *words, int count);
// Log a message safely from multiple processes
void log_msg(const char *fmt, ...);

#endif /* UTILS_H */
