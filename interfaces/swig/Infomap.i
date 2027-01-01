// The bindings of the engine for Python and R.
//
// SWIG wraps what these files declare and does not read the headers in src/, so a public
// function in a header is not in a package until it is declared here. The two packages reach
// the engine through their own classes, which have the documented API. What is declared is
// what those classes use, and the tree nodes that Python hands out.

%module infomap

// addNodes() and addStateNodes() take a column of names or one of weights. SWIG says that the
// first hides the second, but both packages tell the values apart when they call.
#pragma SWIG nowarn=509

%include "exceptions.i"

%{
#include "src/Infomap.h"

using namespace infomap;
%}

#ifdef SWIGPYTHON
// Comes with the vectors, and nothing here returns one
%ignore swig::SwigPyIterator;
#endif

%include "std_string.i"
%include "std_vector.i"

namespace std {
// Templates without a name: they convert values, and make no class
%template() std::vector<unsigned int>;
%template() std::vector<double>;
%template() std::vector<std::string>;
}

#ifdef SWIGPYTHON
%include "Python.i"
#else
%include "R.i"
#endif

%include "Network.i"
#ifdef SWIGPYTHON
%include "InfoNode.i"
#endif

// The host's interrupt is polled during a run, on the thread that called it
%exception infomap::InfomapWrapper::run {
  arg1->setInterruptHandler(&infomapHostInterruptPoll, nullptr);
  try {
    $action
  } catch (const infomap::InterruptionError&) {
    arg1->clearInterruptHandler();
#ifdef SWIGPYTHON
    // Propagate the pending KeyboardInterrupt rather than masking it.
    if (PyErr_Occurred()) SWIG_fail;
#endif
    SWIG_exception(SWIG_RuntimeError, "Infomap run interrupted.");
  } catch (const std::exception& e) {
    arg1->clearInterruptHandler();
    SWIG_exception(SWIG_RuntimeError, e.what());
  }
  arg1->clearInterruptHandler();
}

namespace infomap {

class InfomapWrapper {
public:
  InfomapWrapper(const std::string& flags);

  Network& network();

  void setInitialPartition(const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& moduleIds);
  void setMultilayerInitialPartition(const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& moduleIds);

  void run(const std::string& parameters);

  double codelength() const;
  std::vector<double> codelengths() const;
  double getIndexCodelength() const;
  double getModuleCodelength() const;
  double getOneLevelCodelength() const;
  double getRelativeCodelengthSavings() const;
  double getEntropyRate();

  unsigned int maxTreeDepth() const;
  unsigned int numTopModules() const;
  unsigned int numNonTrivialTopModules() const;
  unsigned int numLeafNodes() const;

  std::string getName(unsigned int id) const;
  std::map<unsigned int, std::string> getNames() const;
  std::map<unsigned int, std::string> getStateNames() const;
  std::map<unsigned int, unsigned int> getModules(int level, bool states);
  std::map<unsigned int, std::vector<unsigned int>> getMultilevelModules(bool states);

  std::string writeTree(const std::string& filename, bool states);
  std::string writeFlowTree(const std::string& filename, bool states);
  std::string writeNewickTree(const std::string& filename, bool states);
  std::string writeJsonTree(const std::string& filename, bool states);
  std::string writeCsvTree(const std::string& filename, bool states);
  std::string writeClu(const std::string& filename, bool states, int moduleIndexLevel);
  void writeStateNetwork(const std::string& filename) const;
  void writePajekNetwork(const std::string& filename, bool printFlow) const;

#ifdef SWIGPYTHON
  // Runs on a network that the caller keeps alive
  InfomapWrapper(const std::string& flags, Network& network);

  std::vector<unsigned int> getInitialPartitionLayerIds() const;
  std::vector<unsigned int> getInitialPartitionNodeIds() const;
  std::vector<unsigned int> getInitialPartitionModuleIds() const;

  bool haveModules() const;
  double getMetaCodelength(bool unweighted = false) const;
  double getEffectiveNumModules(int level);
  ResultSummary getSummary();
  std::string provenanceJson() const;

  InfomapIterator iterTree(int maxClusterLevel);
  InfomapIteratorPhysical iterTreePhysical(int maxClusterLevel);
  InfomapLeafModuleIterator iterLeafModules(int maxClusterLevel = 1);
  InfomapLeafIterator iterLeafNodes(int maxClusterLevel);
  InfomapLeafIteratorPhysical iterLeafNodesPhysical(int maxClusterLevel);

  %extend {
    double elapsedTime() { return $self->getElapsedTime().getElapsedTimeInSec(); }

    bool haveMemory() { return $self->getConfig().haveMemory(); }
    bool haveStateInput() { return $self->getConfig().stateInput; }
    bool haveMultilayerInput() { return $self->getConfig().multilayerInput; }
    bool isMultilayerNetwork() { return $self->getConfig().isMultilayerNetwork(); }
    bool flowModelIsSet() { return $self->getConfig().flowModelIsSet; }

    bool haveLinksThatAreLeftOutBy(double weightThreshold, bool noSelfLinks) { return $self->network().haveLinksThatAreLeftOutBy(weightThreshold, noSelfLinks); }

    // For the tests: no option sets it
    void _setClusterDataIsHard(bool value) { $self->getConfig().clusterDataIsHard = value; }

    PyObject* nodeColumns(int level, bool states) { return infomap::nodeColumns(*$self, level, states); }
    PyObject* linkColumns(bool flow) { return infomap::linkColumns(*$self, flow); }
  }
#endif

#ifdef SWIGR
  // Python builds the network with the functions of Network
  void readInputData(std::string filename, bool accumulate);

  void addNodes(const std::vector<unsigned int>& ids);
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names);
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights);
  void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights);
  void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights);
  void addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names);
  void addMetaData(unsigned int nodeId, int meta);
  void setBipartiteStartId(unsigned int startId);

  void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights);
  bool removeLink(unsigned int sourceId, unsigned int targetId);
  void addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight);
  void addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights);
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight);
  void addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights);
  void addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight);
  void addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<double>& weights);

  double getMaxEntropy();
  NodeData getNodeData(int level, bool states);
  std::vector<LinkResult> getLinkResults() const;
#endif
};

} // namespace infomap
