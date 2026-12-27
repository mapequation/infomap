%module infomap

%{
/* Includes the header in the wrapper code */
#include "src/network/Network.h"
#include "src/network/NetworkColumns.h"
#include "src/output/NetworkOutput.h"
%}

%include "std_string.i"
%include "StateNetwork.i"

namespace std {
    // No name: SWIG converts the names columns without a class for them
    %template() std::vector<std::string>;
}

/* Parse the header file to generate wrappers */
%include "src/network/Network.h"

%extend infomap::Network
{
	void writeStateNetwork(const std::string& filename) const { infomap::writeStateNetwork(*self, filename); }
	void writePajekNetwork(const std::string& filename, bool printFlow = false) const { infomap::writePajekNetwork(*self, filename, printFlow); }
	void addLinks(const std::vector<unsigned int>& sourceIds, const std::vector<unsigned int>& targetIds, const std::vector<double>& weights) { infomap::addLinks(*self, sourceIds, targetIds, weights); }
	void addMultilayerLinks(const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights) { infomap::addMultilayerLinks(*self, sourceLayerIds, sourceNodeIds, targetLayerIds, targetNodeIds, weights); }
	void addMultilayerIntraLinks(const std::vector<unsigned int>& layerIds, const std::vector<unsigned int>& sourceNodeIds, const std::vector<unsigned int>& targetNodeIds, const std::vector<double>& weights) { infomap::addMultilayerIntraLinks(*self, layerIds, sourceNodeIds, targetNodeIds, weights); }
	void addMultilayerInterLinks(const std::vector<unsigned int>& sourceLayerIds, const std::vector<unsigned int>& nodeIds, const std::vector<unsigned int>& targetLayerIds, const std::vector<double>& weights) { infomap::addMultilayerInterLinks(*self, sourceLayerIds, nodeIds, targetLayerIds, weights); }
}

#ifdef SWIGPYTHON
%extend infomap::Network
{
	void addNodes(const std::vector<unsigned int>& ids) { infomap::addNodes(*self, ids); }
	void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names) { infomap::addNodes(*self, ids, names); }
	void addNodes(const std::vector<unsigned int>& ids, const std::vector<double>& weights) { infomap::addNodes(*self, ids, weights); }
	void addNodes(const std::vector<unsigned int>& ids, const std::vector<std::string>& names, const std::vector<double>& weights) { infomap::addNodes(*self, ids, names, weights); }
	void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds) { infomap::addStateNodes(*self, ids, physIds); }
	void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names) { infomap::addStateNodes(*self, ids, physIds, names); }
	void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<double>& weights) { infomap::addStateNodes(*self, ids, physIds, weights); }
	void addStateNodes(const std::vector<unsigned int>& ids, const std::vector<unsigned int>& physIds, const std::vector<std::string>& names, const std::vector<double>& weights) { infomap::addStateNodes(*self, ids, physIds, names, weights); }
	void addNames(const std::vector<unsigned int>& ids, const std::vector<std::string>& names) { infomap::addNames(*self, ids, names); }

	%insert("python") %{

		@property
		def is_multilayer_network(self):
			"""True if the network have multiple layers.

			Returns
			-------
			bool
				Is multilayer network
			"""
			return self.isMultilayerNetwork()

		def add_multilayer_node(self, state_id, layer_id, node_id, weight=1.0, name=None):
			"""Add a multilayer node with predefined state id.

			Parameters
			----------
			state_id : int
				The unique id for the state node
			layer_id : int
				The layer of the state node
			node_id : int
				The physical node id of the state node
			weight : float
				The optional weight of the state node, default 1.0
			name : str, optional
				The optional name of the state node, exposed as
				``Result.state_names``. An already existing state node
				keeps its name.
			
			Returns
			-------
			int
				The state id
			"""
			if name is None:
				return self.addMultilayerNode(state_id, layer_id, node_id, weight)
			return self.addMultilayerNode(state_id, layer_id, node_id, weight, name)

		def add_multilayer_state_link(self, source_state_id, source_layer_id, source_node_id, target_state_id, target_layer_id, target_node_id, weight=1.0):
			"""Add a multilayer link with predefined state ids.

			Parameters
			----------
			source_state_id : int
				The unique id for the source state node
			source_layer_id : int
				The layer of the source state node
			source_node_id : int
				The physical node id of the source state node
			target_state_id : int
				The unique id for the target state node
			target_layer_id : int
				The layer of the target state node
			target_node_id : int
				The physical node id of the target state node
			weight : float
				The optional weight of the link, default 1.0
			
			Returns
			-------
			int
				The state id
			"""
			return self.addMultilayerLink(source_state_id, source_layer_id, source_node_id, target_state_id, target_layer_id, target_node_id, weight)

	%}
}
#endif