// What only the R package needs: native vectors out, the console, and the command line.

%{
#include "src/config/ProgramInterface.h" // CleanExit
#include "src/utils/Log.h"

#include <R_ext/Print.h>
#include <R_ext/Utils.h>
#include <Rinternals.h>
#include <climits>
#include <ostream>
#include <streambuf>

namespace {

// R_ToplevelExec contains R_CheckUserInterrupt's longjmp (so C++ destructors run)
// and reports a pending interrupt as a non-TRUE result. R main thread only.
// A cancel surfaces to R as a plain error (-> Rf_error), NOT an "interrupt"
// condition — handle with tryCatch(error=), not tryCatch(interrupt=).
void infomapRCheckInterrupt(void*) { R_CheckUserInterrupt(); }
bool infomapHostInterruptPoll(void*) { return R_ToplevelExec(infomapRCheckInterrupt, nullptr) != TRUE; }

} // namespace
%}

// R's main(): a run from command-line flags, where the first positional
// argument is the network file and the second the output directory. The
// native run(flags) lives in main.cpp, which the R package does not compile,
// and the library config that Infomap(args = ) builds reads the first
// positional as the output directory (#1442). Errors reach R as errors, not
// exit codes, and an interrupt is polled as in InfomapWrapper::run().
%inline %{
namespace infomap {
int runCli(const std::string& flags)
{
  try {
    InfomapWrapper im(Config(flags, true));
    im.setInterruptHandler(&infomapHostInterruptPoll, nullptr);
    im.run();
  } catch (const CleanExit&) {
    // --help, --version and --print-json-parameters ask for no run.
  }
  return 0;
}

// Whether the flags choose a flow model, which a directed igraph graph then leaves as it is
bool flagsSetFlowModel(const std::string& flags) { return Config(flags).flowModelIsSet; }
}
%}

// Route Infomap log output through Rprintf/REprintf so the
// optimizer's progress text appears in the R console (and obeys R's
// output buffering / sink redirection) instead of going to a null sink.
// The hook is exposed to R as `infomap::initRLogging()` and called from
// the package's .onLoad.
%{
namespace {

class RPrintStreambuf : public std::streambuf {
protected:
  int_type overflow(int_type c) override
  {
    if (c != traits_type::eof()) {
      char ch = static_cast<char>(c);
      Rprintf("%c", ch);
    }
    return c;
  }
  std::streamsize xsputn(const char* s, std::streamsize n) override
  {
    Rprintf("%.*s", static_cast<int>(n), s);
    return n;
  }
};

} // namespace

namespace infomap {
void initRLogging()
{
  static RPrintStreambuf rbuf;
  static std::ostream rstream(&rbuf);
  Log::setOutputStream(rstream);
}
} // namespace infomap
%}

%inline %{
namespace infomap {
void initRLogging();
}
%}

// Bulk result conversions. SWIG R has no output conversion for
// std::map or for structs (it hands R an opaque pointer, or an S4 class that
// R CMD check flags as undocumented), so the result getters return native R
// vectors here, built in one C++ call instead of one SWIG call per node.
%{
namespace {

// Ids beyond R's integer range become NA, as as.integer() would make them.
SEXP infomapRIntegers(const std::vector<unsigned int>& values)
{
  SEXP out = Rf_allocVector(INTSXP, static_cast<R_xlen_t>(values.size()));
  int* p = INTEGER(out);
  for (std::size_t i = 0; i < values.size(); ++i)
    p[i] = values[i] > static_cast<unsigned int>(INT_MAX) ? NA_INTEGER : static_cast<int>(values[i]);
  return out;
}

SEXP infomapRDoubles(const std::vector<double>& values)
{
  SEXP out = Rf_allocVector(REALSXP, static_cast<R_xlen_t>(values.size()));
  std::copy(values.begin(), values.end(), REAL(out));
  return out;
}

// A named R list filled column by column; each column is stored in the
// protected list as soon as it is built.
class RColumns {
public:
  explicit RColumns(int numColumns)
      : m_list(Rf_protect(Rf_allocVector(VECSXP, numColumns))),
        m_names(Rf_protect(Rf_allocVector(STRSXP, numColumns))) {}

  void add(const char* name, SEXP column)
  {
    SET_VECTOR_ELT(m_list, m_size, column);
    SET_STRING_ELT(m_names, m_size, Rf_mkChar(name));
    ++m_size;
  }

  SEXP finish()
  {
    Rf_setAttrib(m_list, R_NamesSymbol, m_names);
    Rf_unprotect(2);
    return m_list;
  }

private:
  SEXP m_list;
  SEXP m_names;
  int m_size = 0;
};

// Names `out` by the ids (keys) of `map`, in id order; returns `out`.
template <typename Map>
SEXP infomapRNameById(SEXP out, const Map& map)
{
  Rf_protect(out);
  SEXP names = Rf_protect(Rf_allocVector(STRSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_STRING_ELT(names, i++, Rf_mkChar(std::to_string(entry.first).c_str()));
  Rf_setAttrib(out, R_NamesSymbol, names);
  Rf_unprotect(2);
  return out;
}

// Id -> module map as an integer vector named by id.
SEXP infomapRNamedIntegers(const std::map<unsigned int, unsigned int>& map)
{
  std::vector<unsigned int> values;
  values.reserve(map.size());
  for (const auto& entry : map)
    values.push_back(entry.second);
  return infomapRNameById(infomapRIntegers(values), map);
}

// Id -> module path map as a list of integer vectors named by id.
SEXP infomapRNamedIntegerVectors(const std::map<unsigned int, std::vector<unsigned int>>& map)
{
  SEXP out = Rf_protect(Rf_allocVector(VECSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_VECTOR_ELT(out, i++, infomapRIntegers(entry.second));
  Rf_unprotect(1);
  return infomapRNameById(out, map);
}

// Id -> name map as a character vector named by id.
SEXP infomapRNamedStrings(const std::map<unsigned int, std::string>& map)
{
  SEXP out = Rf_protect(Rf_allocVector(STRSXP, static_cast<R_xlen_t>(map.size())));
  R_xlen_t i = 0;
  for (const auto& entry : map)
    SET_STRING_ELT(out, i++, Rf_mkCharLen(entry.second.data(), static_cast<int>(entry.second.size())));
  Rf_unprotect(1);
  return infomapRNameById(out, map);
}

} // namespace
%}

// Id-keyed std::map results become R vectors named by id, in id order. The maps
// get no %template, whose typemaps would replace these.
// SWIG R's typemaps for character vectors (R type, overload check, coercion)
// are written for std::vector<std::basic_string<char> >, which std::string
// does not match here, so the names columns of the batch setters take them over.
%apply std::vector<std::basic_string<char> >& { const std::vector<std::string>& };
%typemap(out) std::map<unsigned int, unsigned int>
  %{ $result = infomapRNamedIntegers($1); %}
%typemap(out) std::map<unsigned int, std::vector<unsigned int>>
  %{ $result = infomapRNamedIntegerVectors($1); %}
%typemap(out) std::map<unsigned int, std::string>
  %{ $result = infomapRNamedStrings($1); %}

%typemap(out) std::vector<double>
  %{ $result = infomapRDoubles($1); %}

%typemap(rtype) std::vector<double> "numeric";
%typemap(scoerceout) std::vector<double> %{ %}
%typemap(rtype) std::map<unsigned int, unsigned int> "integer";
%typemap(rtype) std::map<unsigned int, std::vector<unsigned int>> "list";
%typemap(rtype) std::map<unsigned int, std::string> "character";
%typemap(scoerceout) std::map<unsigned int, unsigned int>,
  std::map<unsigned int, std::vector<unsigned int>>,
  std::map<unsigned int, std::string> %{ %}

namespace infomap {
struct NodeData;
struct LinkResult;
}

%typemap(out) infomap::NodeData
{
  const infomap::NodeData& d = $1;
  RColumns columns(10);
  columns.add("node_id", infomapRIntegers(d.node_id));
  columns.add("state_id", infomapRIntegers(d.state_id));
  columns.add("module_id", infomapRIntegers(d.module_id));
  columns.add("flow", infomapRDoubles(d.flow));
  columns.add("depth", infomapRIntegers(d.depth));
  columns.add("layer_id", infomapRIntegers(d.layer_id));
  columns.add("child_index", infomapRIntegers(d.child_index));
  columns.add("modular_centrality", infomapRDoubles(d.modular_centrality));
  columns.add("path_flat", infomapRIntegers(d.path_flat));
  columns.add("path_len", infomapRIntegers(d.path_len));
  $result = columns.finish();
}

%typemap(out) std::vector<infomap::LinkResult>
{
  const std::vector<infomap::LinkResult>& links = $1;
  std::vector<unsigned int> source, target;
  std::vector<double> weight, flow;
  source.reserve(links.size());
  target.reserve(links.size());
  weight.reserve(links.size());
  flow.reserve(links.size());
  for (const auto& link : links) {
    source.push_back(link.source);
    target.push_back(link.target);
    weight.push_back(link.weight);
    flow.push_back(link.flow);
  }
  RColumns columns(4);
  columns.add("source", infomapRIntegers(source));
  columns.add("target", infomapRIntegers(target));
  columns.add("weight", infomapRDoubles(weight));
  columns.add("flow", infomapRDoubles(flow));
  $result = columns.finish();
}

%typemap(rtype) infomap::NodeData, std::vector<infomap::LinkResult> "list";
%typemap(scoerceout) infomap::NodeData, std::vector<infomap::LinkResult> %{ %}
