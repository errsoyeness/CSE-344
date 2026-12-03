#ifndef SIGNALS_H
#define SIGNALS_H

/* block SIGINT in the calling thread so that all later threads inherit the block;
 * call this in main BEFORE creating any other thread */
int signals_block_in_main(void);

/* the function that the dedicated signal thread runs;
 * it waits for SIGINT and then triggers shutdown */
void *signal_thread_main(void *arg);

#endif
