#ifndef COURIER_H
#define COURIER_H

/* the function that each courier thread runs;
 * the argument must point to that courier's courier_t slot */
void *courier_main(void *arg);

#endif
