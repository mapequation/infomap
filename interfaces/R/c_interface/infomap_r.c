/*
 * What R needs around the C interface: R vectors as columns in, columns as R vectors out, the
 * console and the interrupts. Each function here is a .Call() of c_bindings.R and passes the names
 * of tables and columns through, so a new one needs no change here.
 */
#include "infomap.h"

#include <R_ext/Print.h>
#include <R_ext/RS.h>
#include <R_ext/Rdynload.h>
#include <R_ext/Utils.h>
#include <Rinternals.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>

/* The two are freed together, the engine first, when nothing in R refers to either */
typedef struct {
  infomap_handle* network;
  infomap_handle* engine;
} session;

/* ---- Columns out ---- */

typedef struct {
  SEXP last; /* Of a pairlist that the caller protects, tagged by the names */
  int is_complete;
} answer;

typedef struct {
  answer* to;
  const infomap_column* column;
} arrival;

static SEXP as_strings(const infomap_column* column)
{
  const char* text = column->data;
  R_xlen_t n = 0;
  for (size_t i = 0; i < column->size; ++i)
    n += text[i] == '\0';
  SEXP out = Rf_protect(Rf_allocVector(STRSXP, n));
  for (R_xlen_t i = 0; i < n; ++i, text += strlen(text) + 1)
    SET_STRING_ELT(out, i, Rf_mkCharCE(text, CE_UTF8));
  Rf_unprotect(1);
  return out;
}

static SEXP as_vector(const infomap_column* column)
{
  const R_xlen_t n = (R_xlen_t)column->size;
  SEXP out;
  if (column->type == 's')
    return as_strings(column);
  if (column->type == 'd') {
    out = Rf_allocVector(REALSXP, n);
    if (n > 0)
      memcpy(REAL(out), column->data, column->size * sizeof(double));
  } else if (column->type == 'I') {
    const uint32_t* values = column->data;
    out = Rf_allocVector(INTSXP, n);
    for (R_xlen_t i = 0; i < n; ++i) /* R has no larger integer */
      INTEGER(out)[i] = values[i] > INT_MAX ? NA_INTEGER : (int)values[i];
  } else {
    const unsigned char* values = column->data;
    out = Rf_allocVector(LGLSXP, n);
    for (R_xlen_t i = 0; i < n; ++i)
      LOGICAL(out)[i] = values[i];
  }
  return out;
}

static void take_column(void* data)
{
  const arrival* arrived = data;
  SEXP vector = Rf_protect(as_vector(arrived->column));
  SEXP cell = Rf_protect(Rf_cons(vector, R_NilValue));
  SET_TAG(cell, Rf_install(arrived->column->name));
  SETCDR(arrived->to->last, cell);
  arrived->to->last = cell;
  Rf_unprotect(2);
}

/* R leaves by longjmp when it is out of memory, which must not pass through the engine */
static void emit(void* context, const infomap_column* column)
{
  arrival arrived = { context, column };
  if (!R_ToplevelExec(take_column, &arrived))
    arrived.to->is_complete = 0;
}

static SEXP start_answer(answer* to)
{
  SEXP first = Rf_protect(Rf_cons(R_NilValue, R_NilValue));
  to->last = first;
  to->is_complete = 1;
  return first;
}

/* The answer as a named list, or an error in R */
static SEXP finish_answer(const answer* to, SEXP first, int status)
{
  if (status == INFOMAP_INTERRUPTED)
    Rf_error("Infomap run interrupted.");
  if (!to->is_complete)
    Rf_error("Not enough memory for the results of Infomap.");
  for (SEXP cell = CDR(first); status != INFOMAP_OK && cell != R_NilValue; cell = CDR(cell))
    if (TAG(cell) == Rf_install("error"))
      Rf_error("%s", Rf_translateChar(STRING_ELT(CAR(cell), 0)));
  SEXP out = Rf_PairToVectorList(CDR(first));
  Rf_unprotect(1);
  return out;
}

/* ---- Columns in ---- */

static infomap_column as_text(SEXP strings)
{
  const R_xlen_t n = XLENGTH(strings);
  size_t size = 0;
  for (R_xlen_t i = 0; i < n; ++i)
    size += strlen(Rf_translateCharUTF8(STRING_ELT(strings, i))) + 1;
  char* text = R_alloc(size + 1, 1);
  char* end = text;
  for (R_xlen_t i = 0; i < n; ++i) {
    const char* value = Rf_translateCharUTF8(STRING_ELT(strings, i));
    const size_t length = strlen(value) + 1;
    memcpy(end, value, length);
    end += length;
  }
  const infomap_column column = { NULL, 's', text, size, 0 };
  return column;
}

/* R frees the columns when the .Call() is over */
static infomap_column* as_columns(SEXP list)
{
  const R_xlen_t n = XLENGTH(list);
  SEXP names = Rf_getAttrib(list, R_NamesSymbol);
  infomap_column* columns = (infomap_column*)R_alloc(n + 1, sizeof(infomap_column));
  for (R_xlen_t i = 0; i < n; ++i) {
    SEXP values = VECTOR_ELT(list, i);
    infomap_column column = { NULL, 'i', NULL, (size_t)XLENGTH(values), 0 };
    switch (TYPEOF(values)) {
    case STRSXP:
      column = as_text(values);
      break;
    case REALSXP:
      column.type = 'd';
      column.data = REAL(values);
      break;
    case INTSXP:
      column.data = INTEGER(values);
      break;
    case LGLSXP:
      column.data = LOGICAL(values);
      break;
    default:
      Rf_error("Infomap takes no column of type %s.", Rf_type2char(TYPEOF(values)));
    }
    column.name = CHAR(STRING_ELT(names, i));
    columns[i] = column;
  }
  return columns;
}

static const char* as_argument(SEXP string) { return Rf_translateCharUTF8(Rf_asChar(string)); }

/* ---- The console ---- */

static void print_line(unsigned int level, const char* line)
{
  (void)level;
  Rprintf("%s\n", line);
}

/* A pending interrupt leaves R_CheckUserInterrupt by longjmp, which R_ToplevelExec holds */
static void check_interrupt(void* data)
{
  (void)data;
  R_CheckUserInterrupt();
}

static int is_interrupted(void* context)
{
  (void)context;
  return !R_ToplevelExec(check_interrupt, NULL);
}

/* ---- .Call() ---- */

static void free_session(SEXP pointer)
{
  session* s = R_ExternalPtrAddr(pointer);
  if (s == NULL)
    return;
  infomap_free(s->engine);
  infomap_free(s->network);
  R_Free(s);
  R_ClearExternalPtr(pointer);
}

static session* get_session(SEXP pointer)
{
  session* s = R_ExternalPtrAddr(pointer);
  if (s == NULL) /* As after saveRDS() and readRDS() */
    Rf_error("This Infomap object is no longer there. Make a new one.");
  return s;
}

static infomap_handle* get_handle(SEXP pointer, SEXP of_network)
{
  const session* s = get_session(pointer);
  return Rf_asLogical(of_network) ? s->network : s->engine;
}

SEXP infomap_r_new(SEXP options)
{
  const char* flags = as_argument(options);
  session* s = R_Calloc(1, session);
  SEXP pointer = Rf_protect(R_MakeExternalPtr(s, R_NilValue, R_NilValue));
  R_RegisterCFinalizerEx(pointer, free_session, TRUE);
  answer to;
  SEXP first = start_answer(&to);
  s->network = infomap_new_network(flags, emit, &to);
  if (s->network != NULL)
    s->engine = infomap_new_engine(flags, s->network, emit, &to);
  finish_answer(&to, first, s->engine != NULL ? INFOMAP_OK : INFOMAP_ERROR);
  Rf_unprotect(1);
  return pointer;
}

SEXP infomap_r_put(SEXP pointer, SEXP of_network, SEXP table, SEXP columns)
{
  infomap_handle* handle = get_handle(pointer, of_network);
  const infomap_column* in = as_columns(columns);
  answer to;
  SEXP first = start_answer(&to);
  const int status = infomap_put(handle, as_argument(table), in, (size_t)XLENGTH(columns), emit, &to);
  return finish_answer(&to, first, status);
}

SEXP infomap_r_get(SEXP pointer, SEXP of_network, SEXP table, SEXP arguments)
{
  infomap_handle* handle = get_handle(pointer, of_network);
  const infomap_column* in = as_columns(arguments);
  answer to;
  SEXP first = start_answer(&to);
  const int status = infomap_get(handle, as_argument(table), in, (size_t)XLENGTH(arguments), emit, &to);
  return finish_answer(&to, first, status);
}

SEXP infomap_r_add_link(SEXP pointer, SEXP source, SEXP target, SEXP weight)
{
  const int status = infomap_add_link(get_session(pointer)->network, Rf_asReal(source), Rf_asReal(target), Rf_asReal(weight));
  return Rf_ScalarLogical(status == INFOMAP_OK);
}

SEXP infomap_r_run(SEXP pointer, SEXP options)
{
  answer to;
  infomap_handle* engine = get_session(pointer)->engine;
  const char* flags = as_argument(options);
  SEXP first = start_answer(&to);
  const int status = infomap_run(engine, flags, is_interrupted, emit, &to);
  return finish_answer(&to, first, status);
}

SEXP infomap_r_main(SEXP arguments)
{
  answer to;
  const char* flags = as_argument(arguments);
  SEXP first = start_answer(&to);
  const int status = infomap_main(flags, is_interrupted, emit, &to);
  return finish_answer(&to, first, status);
}

static const R_CallMethodDef calls[] = {
  { "infomap_r_new", (DL_FUNC)&infomap_r_new, 1 },
  { "infomap_r_put", (DL_FUNC)&infomap_r_put, 4 },
  { "infomap_r_get", (DL_FUNC)&infomap_r_get, 4 },
  { "infomap_r_add_link", (DL_FUNC)&infomap_r_add_link, 4 },
  { "infomap_r_run", (DL_FUNC)&infomap_r_run, 2 },
  { "infomap_r_main", (DL_FUNC)&infomap_r_main, 1 },
  { NULL, NULL, 0 }
};

void R_init_infomap(DllInfo* dll)
{
  R_registerRoutines(dll, NULL, calls, NULL, NULL);
  R_useDynamicSymbols(dll, FALSE);
  infomap_set_log(print_line);
}
