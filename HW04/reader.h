#ifndef READER_H
#define READER_H

// The main function that starts the reader process
// It is called by the child process immediately after fork()
void run_reader(int reader_id, const char *filename, int pipe_write_fd);

#endif
