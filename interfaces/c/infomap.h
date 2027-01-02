/*
 * The C interface of Infomap: columns in, columns out. Everything that a language binding needs
 * goes through these functions, so that the rest of the engine can change without it.
 *
 * A network takes its input as tables (infomap_put), an engine runs on a network (infomap_run),
 * and what they have is read as tables (infomap_get). README.md lists the tables.
 */
#ifndef INFOMAP_C_H_
#define INFOMAP_C_H_

#include <stddef.h>

#if defined(_WIN32)
#define INFOMAP_API __declspec(dllexport)
#else
#define INFOMAP_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * One column of a table. The type is a code of Python's struct module: one of d f q i h b Q I H B
 * for numbers, ? for true or false in one byte, and s for UTF-8 text with a null after each value.
 * `size` counts the values, and for text the bytes with the nulls. `stride` is the number of bytes
 * from one value to the next, and 0 when they lie side by side, so a column of a matrix needs no
 * copy.
 */
typedef struct {
  const char* name;
  char type;
  const void* data;
  size_t size;
  size_t stride;
} infomap_column;

/* Takes one column of an answer. What it points to is valid during the call only. */
typedef void (*infomap_emit)(void* context, const infomap_column* column);

/* Asked now and then on the thread that runs. Another answer than 0 stops the run. */
typedef int (*infomap_interrupt)(void* context);

/* Takes one line of the log, on the thread that made the call. */
typedef void (*infomap_log)(unsigned int level, const char* line);

typedef struct infomap_handle infomap_handle; /* A network or an engine */

enum { INFOMAP_OK = 0,
       INFOMAP_ERROR = 1, /* What is wrong has been emitted as the text column "error" */
       INFOMAP_INTERRUPTED = 2 };

/* `options` are those of the command line. Null after an error. */
INFOMAP_API infomap_handle* infomap_new_network(const char* options, infomap_emit emit, void* context);

/* The network has to outlive the engine. */
INFOMAP_API infomap_handle* infomap_new_engine(const char* options, infomap_handle* network, infomap_emit emit, void* context);

INFOMAP_API void infomap_free(infomap_handle* handle);

INFOMAP_API int infomap_put(infomap_handle* handle, const char* table, const infomap_column* columns, size_t num_columns, infomap_emit emit, void* context);

/* One link, for a loop that adds them one by one. Says only if it went well. */
INFOMAP_API int infomap_add_link(infomap_handle* network, double source_id, double target_id, double weight);

INFOMAP_API int infomap_run(infomap_handle* engine, const char* options, infomap_interrupt interrupt, infomap_emit emit, void* context);

/* `columns` are the arguments of the table, such as "level", with one value each. */
INFOMAP_API int infomap_get(infomap_handle* handle, const char* table, const infomap_column* columns, size_t num_columns, infomap_emit emit, void* context);

/* The command line program. Its exit code is emitted as "exit_code". */
INFOMAP_API int infomap_main(const char* arguments, infomap_interrupt interrupt, infomap_emit emit, void* context);

/* Sends the log to a function instead of the standard output. Null sends it back. */
INFOMAP_API void infomap_set_log(infomap_log log);

#ifdef __cplusplus
}
#endif

#endif /* INFOMAP_C_H_ */
