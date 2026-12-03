#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <pthread.h>
#include <errno.h>
#include "shm.h"
#include "reader.h"

// Capacity for the internal buffer used between reader threads and parser thread
#define INTERNAL_BUF_CAP 256

// Internal circular buffer (local to this process, NOT shared memory)
typedef struct {
    log_entry_t buf[INTERNAL_BUF_CAP]; // Array of parsed log entries
    int         head, tail, count;     // Variables to manage the circular buffer
    int         done;                  // Set to 1 when all reader threads finish
    pthread_mutex_t mtx;               // Standard local mutex
    pthread_cond_t  not_full;          // Stops reader if buffer is full
    pthread_cond_t  not_empty;         // Stops parser if buffer is empty
} internal_buf_t;

// State shared among all threads inside a single Reader Process
typedef struct {
    int            reader_id;          // ID of this reader process
    const char    *filename;           // Name of the log file it is reading
    int            pipe_write_fd;      // Pipe used to send heartbeats to Watchdog
    int            fd;                 // Open file descriptor
    off_t          file_size;          // Total size of the log file in bytes
    internal_buf_t ibuf;               // The internal buffer for parsed lines
    int            num_threads;        // Number of reader threads
    int            finished_threads;   // Count of how many threads have finished
} reader_state_t;

// Arguments passed to each reader thread
typedef struct {
    reader_state_t *rs;                // Pointer to the shared reader state
    int             thread_idx;        // Index of this specific thread
    off_t           range_start;       // Byte offset where this thread starts reading
    off_t           range_end;         // Byte offset where this thread stops reading
} reader_thread_arg_t;

// Add a parsed log entry to the internal buffer
static void ibuf_push(internal_buf_t *b, log_entry_t *e) {
    pthread_mutex_lock(&b->mtx);
    
    // Wait if the buffer is full
    while (b->count == INTERNAL_BUF_CAP) {
        pthread_cond_wait(&b->not_full, &b->mtx);
    }
        
    b->buf[b->tail] = *e;
    b->tail = (b->tail + 1) % INTERNAL_BUF_CAP;
    b->count++;
    
    // Wake up the parser thread
    pthread_cond_signal(&b->not_empty);
    pthread_mutex_unlock(&b->mtx);
}

// Take a log entry from the internal buffer. Returns -1 if finished.
static int ibuf_pop(internal_buf_t *b, log_entry_t *out) {
    pthread_mutex_lock(&b->mtx);
    
    // Wait if the buffer is empty
    while (b->count == 0) {
        if (b->done) {
            pthread_mutex_unlock(&b->mtx);
            return -1; // All reader threads finished and buffer is empty
        }
        pthread_cond_wait(&b->not_empty, &b->mtx);
    }
    
    *out = b->buf[b->head];
    b->head = (b->head + 1) % INTERNAL_BUF_CAP;
    b->count--;
    
    // Wake up the reader threads
    pthread_cond_signal(&b->not_full);
    pthread_mutex_unlock(&b->mtx);
    
    return 0;
}

// Convert a single line of text into a log_entry_t structure
// Returns 1 if successful, 0 if the line is bad
static int parse_log_line(const char *line, log_entry_t *out) {
    memset(out, 0, sizeof(*out));

    // Extract Timestamp
    if (line[0] != '[') return 0;
    const char *ts_end = strchr(line + 1, ']');
    if (!ts_end) return 0;
    size_t ts_len = (size_t)(ts_end - line - 1);
    if (ts_len == 0 || ts_len >= MAX_TS_LEN) return 0;
    strncpy(out->timestamp, line + 1, ts_len);
    out->timestamp[ts_len] = '\0';

    // Move to the Level section
    const char *p = ts_end + 1;
    while (*p == ' ') p++;
    if (*p != '[') return 0;
    p++;

    // Extract Level
    const char *lv_end = strchr(p, ']');
    if (!lv_end) return 0;
    size_t lv_len = (size_t)(lv_end - p);
    if (lv_len == 0 || lv_len >= 8) return 0;
    char lvbuf[8];
    
    // Remove extra spaces from the level string
    size_t s = 0, e2 = lv_len;
    while (s < lv_len && p[s] == ' ') s++;
    while (e2 > s && p[e2-1] == ' ') e2--;
    if (e2 <= s) return 0;
    strncpy(lvbuf, p + s, e2 - s);
    lvbuf[e2 - s] = '\0';
    
    int li = parse_level(lvbuf);
    if (li < 0) return 0; // Skip if it's an unknown level
    out->level_index = li;
    strncpy(out->level, lvbuf, 7);

    // Move to the Source section
    p = lv_end + 1;
    while (*p == ' ') p++;
    if (*p != '[') return 0;
    p++;

    // Extract Source
    const char *src_end = strchr(p, ']');
    if (!src_end) return 0;
    size_t src_len = (size_t)(src_end - p);
    
    // Remove extra spaces from the source string
    s = 0; e2 = src_len;
    while (s < src_len && p[s] == ' ') s++;
    while (e2 > s && p[e2-1] == ' ') e2--;
    if (e2 <= s || e2 - s >= MAX_SOURCE_LEN) return 0;
    strncpy(out->source, p + s, e2 - s);
    out->source[e2 - s] = '\0';

    // Extract Message
    p = src_end + 1;
    while (*p == ' ') p++;
    
    // Remove the newline character at the end
    size_t msg_len = strlen(p);
    while (msg_len > 0 && (p[msg_len-1] == '\n' || p[msg_len-1] == '\r')) {
        msg_len--;
    }
    if (msg_len >= MAX_MSG_LEN) msg_len = MAX_MSG_LEN - 1;
    strncpy(out->message, p, msg_len);
    out->message[msg_len] = '\0';

    out->is_eof = 0; // This is a real log entry, not an EOF marker
    return 1;
}

// The main function for each reader thread
static void *reader_thread_fn(void *arg) {
    reader_thread_arg_t *rta = (reader_thread_arg_t *)arg;
    reader_state_t      *rs  = rta->rs;

    off_t pos = rta->range_start;

    // Open a separate file descriptor for this thread
    int fd2 = open(rs->filename, O_RDONLY);
    if (fd2 < 0) { 
        perror("Thread file open failed"); 
        goto done; 
    }

    // If this is not the first thread, we might be in the middle of a line
    // We must skip characters until we find the start of the NEXT line
    if (rta->thread_idx > 0) {
        char ch;
        lseek(fd2, pos, SEEK_SET);
        while (pos < rta->range_end) {
            ssize_t r = read(fd2, &ch, 1);
            if (r <= 0) break;
            pos++;
            if (ch == '\n') break; // Found the start of the next line
        }
    }

    // Use standard FILE pointer for easy line-by-line reading
    FILE *f = fdopen(fd2, "r");
    if (!f) { 
        perror("fdopen failed"); 
        close(fd2); 
        goto done; 
    }
    fseeko(f, pos, SEEK_SET);

    char line[MAX_MSG_LEN + 256];
    long lines_processed = 0;
    long malformed       = 0;

    printf("[PID:%d][TID:%ld] Reader thread %d: range [%lld, %lld) bytes\n",
           getpid(), (long)pthread_self(),
           rta->thread_idx, (long long)rta->range_start,
           (long long)rta->range_end);
    fflush(stdout);

    // Read the file line by line
    while (fgets(line, sizeof(line), f)) {
        off_t cur = ftello(f);
        
        // Skip empty lines
        if (line[0] != '\n' && line[0] != '\r' && line[0] != '\0') {
            log_entry_t entry;
            // Parse the line and push it to the internal buffer if successful
            if (parse_log_line(line, &entry)) {
                ibuf_push(&rs->ibuf, &entry);
                lines_processed++;
            } else {
                malformed++;
            }
        }

        // Stop reading if we have passed our assigned byte range
        // We finish processing the current line first
        if (rta->thread_idx < rs->num_threads - 1 && cur > rta->range_end) {
            break;
        }

        // Send a heartbeat message to the Watchdog every 50 lines
        if (lines_processed > 0 && lines_processed % 50 == 0) {
            char hb[128];
            int  hlen = snprintf(hb, sizeof(hb), "[R%d] %ld lines processed\n",
                                 rs->reader_id, lines_processed);
            write(rs->pipe_write_fd, hb, (size_t)hlen);
        }
    }
    fclose(f);

    // Send a final heartbeat when the thread is done
    {
        char hb[128];
        int hlen = snprintf(hb, sizeof(hb), "[R%d] %ld lines processed\n",
                            rs->reader_id, lines_processed);
        write(rs->pipe_write_fd, hb, (size_t)hlen);
    }

    printf("[PID:%d][TID:%ld] Reader thread %d: finished, lines_read=%ld, malformed=%ld\n",
           getpid(), (long)pthread_self(),
           rta->thread_idx, lines_processed, malformed);
    fflush(stdout);

done:
    // Mark this thread as finished
    pthread_mutex_lock(&rs->ibuf.mtx);
    rs->finished_threads++;
    if (rs->finished_threads == rs->num_threads) {
        rs->ibuf.done = 1; // All threads are done
    }
    // Wake up parser thread just in case it is waiting
    pthread_cond_signal(&rs->ibuf.not_empty);
    pthread_mutex_unlock(&rs->ibuf.mtx);

    free(rta);
    return NULL;
}

// The parser thread reads from the internal buffer and pushes to Region A
static void *parser_thread_fn(void *arg) {
    reader_state_t *rs = (reader_state_t *)arg;
    log_entry_t entry;

    long dispatched[NUM_LEVELS] = {0};

    // Keep popping entries until the buffer is empty and all readers are done
    while (ibuf_pop(&rs->ibuf, &entry) == 0) {
        push_region_a(&entry);
        dispatched[entry.level_index]++;
    }

    // After all entries are sent, send EOF markers to Region A
    // We must send one EOF marker for each severity level
    for (int l = 0; l < NUM_LEVELS; l++) {
        log_entry_t eof_marker;
        memset(&eof_marker, 0, sizeof(eof_marker));
        eof_marker.is_eof      = 1;
        eof_marker.level_index = l;

        push_region_a(&eof_marker);
        
        // Also safely increment the EOF count in Region A
        pthread_mutex_lock(&g_region_a->input_mutex);
        g_region_a->eof_count_per_level[l]++;
        pthread_mutex_unlock(&g_region_a->input_mutex);
    }

    printf("[PID:%d] Parser thread: dispatched E:%ld W:%ld I:%ld D:%ld -> Region A\n",
           getpid(),
           dispatched[LEVEL_ERROR], dispatched[LEVEL_WARN],
           dispatched[LEVEL_INFO],  dispatched[LEVEL_DEBUG]);
    fflush(stdout);

    return NULL;
}

// Initialize and start the Reader Process
void run_reader(int reader_id, const char *filename, int pipe_write_fd) {
    printf("[PID:%d] Reader %d started. File: %s, Threads: %d\n",
           getpid(), reader_id, filename, g_args.reader_threads);
    fflush(stdout);

    // Open the log file to get its size
    int fd = open(filename, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "[PID:%d] Reader %d: cannot open %s: %s\n",
                getpid(), reader_id, filename, strerror(errno));
        exit(1);
    }

    struct stat st;
    if (fstat(fd, &st) < 0) { 
        perror("fstat failed"); 
        exit(1); 
    }
    off_t file_size = st.st_size;

    // Set up the reader state
    static reader_state_t rs;
    memset(&rs, 0, sizeof(rs));
    rs.reader_id    = reader_id;
    rs.filename     = filename;
    rs.pipe_write_fd = pipe_write_fd;
    rs.fd           = fd;
    rs.file_size    = file_size;
    rs.num_threads  = g_args.reader_threads;

    // Initialize the internal buffer primitives
    pthread_mutex_init(&rs.ibuf.mtx,      NULL);
    pthread_cond_init (&rs.ibuf.not_full,  NULL);
    pthread_cond_init (&rs.ibuf.not_empty, NULL);

    int T = g_args.reader_threads;

    // Create the reader threads
    pthread_t *rtids = malloc((size_t)T * sizeof(pthread_t));
    if (!rtids) { 
        perror("malloc failed"); 
        exit(1); 
    }

    // Divide the file into equal byte ranges for each thread
    off_t range = (file_size + T - 1) / T;
    for (int i = 0; i < T; i++) {
        reader_thread_arg_t *rta = malloc(sizeof(reader_thread_arg_t));
        if (!rta) { 
            perror("malloc failed"); 
            exit(1); 
        }
        rta->rs          = &rs;
        rta->thread_idx  = i;
        rta->range_start = (off_t)i * range;
        rta->range_end   = rta->range_start + range;
        if (rta->range_end > file_size) {
            rta->range_end = file_size;
        }
        pthread_create(&rtids[i], NULL, reader_thread_fn, rta);
    }

    // Create the parser thread
    pthread_t parser_tid;
    pthread_create(&parser_tid, NULL, parser_thread_fn, &rs);

    // Wait for all reader threads to finish
    for (int i = 0; i < T; i++) {
        pthread_join(rtids[i], NULL);
    }
    free(rtids);

    // Wait for the parser thread to finish sending to Region A
    pthread_join(parser_tid, NULL);

    // Clean up
    pthread_mutex_destroy(&rs.ibuf.mtx);
    pthread_cond_destroy(&rs.ibuf.not_full);
    pthread_cond_destroy(&rs.ibuf.not_empty);

    close(fd);
    printf("[PID:%d] Reader %d exiting.\n", getpid(), reader_id);
    fflush(stdout);
}
