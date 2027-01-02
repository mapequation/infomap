// The network, which both packages build and read with these functions.

%{
#include "src/network/Network.h"
#include "src/network/NetworkColumns.h"
%}

%nodefaultctor infomap::Network;
#ifdef SWIGR
// An engine owns the only networks that R sees
%nodefaultdtor infomap::Network;
#endif

namespace infomap {

class Network {
public:
  unsigned int numNodes() const;
  unsigned int numPhysicalNodes() const;
  unsigned int numLinks() const;
  unsigned int bipartiteStartId() const;

#ifdef SWIGPYTHON
  // Without an engine around it
  Network(const std::string& flags);
  bool haveLinksThatAreLeftOutBy(double weightThreshold, bool noSelfLinks) const;
  %extend { bool flowModelIsSet() { return $self->config().flowModelIsSet; } }
#else
  bool haveMemoryInput() const;
#endif

  void readInputData(std::string filename, bool accumulate);

  void addMetaData(unsigned int nodeId, int meta);
  void setBipartiteStartId(unsigned int startId);

  bool addLink(unsigned int sourceId, unsigned int targetId, double weight);
  bool removeLink(unsigned int sourceId, unsigned int targetId);
  void addMultilayerIntraLink(unsigned int layer, unsigned int n1, unsigned int n2, double weight);
  %extend {
    void addMultilayerLink(unsigned int layer1, unsigned int n1, unsigned int layer2, unsigned int n2, double weight) { $self->addMultilayerLink({ layer1, n1 }, { layer2, n2 }, weight); }
    void addMultilayerInterLink(unsigned int layer1, unsigned int n, unsigned int layer2, double interWeight) { $self->addMultilayerInterLink({ layer1, n }, layer2, interWeight); }
  }

  // Whole columns
  %extend {
    void addNodes(const std::vector<unsigned int>& ids) { infomap::addNodes(*$self, ids); }
    void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names) { infomap::addNodes(*$self, ids, names); }
    void addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights) { infomap::addNodes(*$self, ids, weights); }
    void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights) { infomap::addNodes(*$self, ids, names, weights); }
    void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds) { infomap::addStateNodes(*$self, ids, physIds); }
    void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names) { infomap::addStateNodes(*$self, ids, physIds, names); }
    void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights) { infomap::addStateNodes(*$self, ids, physIds, weights); }
    void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights) { infomap::addStateNodes(*$self, ids, physIds, names, weights); }
    void addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names) { infomap::addNames(*$self, ids, names); }

    void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights) { infomap::addLinks(*$self, sourceIds, targetIds, weights); }
    void addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights) { infomap::addMultilayerLinks(*$self, sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights); }
    void addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights) { infomap::addMultilayerIntraLinks(*$self, layerIds, sourceNodeIds, targetNodeIds, weights); }
    void addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<double>& weights) { infomap::addMultilayerInterLinks(*$self, sourceLayerIds, nodeIds, targetLayerIds, weights); }
  }

#ifdef SWIGPYTHON
  %extend {
    void addMultilayerNodes(const std::vector<unsigned int>& stateIds, const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& nodeIds, const std::vector<double>& weights) { infomap::addMultilayerNodes(*$self, stateIds, layerIds, nodeIds, weights); }
    void addLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize) { infomap::addLinksFromNumpy2D(*$self, { links, numRows, numColumns, dtypeKind, itemSize }); }
    void addMultilayerLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize) { infomap::addMultilayerLinksFromNumpy2D(*$self, { links, numRows, numColumns, dtypeKind, itemSize }); }
    void addMultilayerIntraLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize) { infomap::addMultilayerIntraLinksFromNumpy2D(*$self, { links, numRows, numColumns, dtypeKind, itemSize }); }
    void addMultilayerInterLinksFromNumpy2D(PyObject* links, std::size_t numRows, unsigned int numColumns, const std::string& dtypeKind, unsigned int itemSize) { infomap::addMultilayerInterLinksFromNumpy2D(*$self, { links, numRows, numColumns, dtypeKind, itemSize }); }
  }

  // The graph adapters add their state nodes and links one at a time
  %feature("docstring") add_multilayer_node
"Add a multilayer node with a given state id, and return that id. A state node
that already exists keeps its name.";
  %feature("docstring") add_multilayer_state_link
"Add a link between two multilayer nodes with given state ids.";
  %extend {
    unsigned int add_multilayer_node(unsigned int state_id, unsigned int layer_id, unsigned int node_id, double weight = 1.0, const char* name = nullptr)
    {
      return $self->addMultilayerNode(state_id, { layer_id, node_id }, weight, name == nullptr ? "" : name);
    }
    void add_multilayer_state_link(unsigned int source_state_id, unsigned int source_layer_id, unsigned int source_node_id, unsigned int target_state_id, unsigned int target_layer_id, unsigned int target_node_id, double weight = 1.0)
    {
      $self->addMultilayerLink(source_state_id, { source_layer_id, source_node_id }, target_state_id, { target_layer_id, target_node_id }, weight);
    }
  }
#endif
};

} // namespace infomap
