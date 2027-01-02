/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef STATE_NODE_H_
#define STATE_NODE_H_

#include <memory>
#include <string>
#include <utility>

namespace infomap {

// The name of a state node, which few networks give: one pointer until there is one
class NodeName {
public:
  NodeName() = default;
  NodeName(std::string name) : m_name(name.empty() ? nullptr : std::make_unique<std::string>(std::move(name))) {}
  NodeName(const NodeName& other) : m_name(other.m_name ? std::make_unique<std::string>(*other.m_name) : nullptr) {}
  NodeName(NodeName&&) noexcept = default;
  NodeName& operator=(NodeName other) noexcept
  {
    m_name.swap(other.m_name);
    return *this;
  }

  bool empty() const noexcept { return !m_name; }
  const std::string& str() const noexcept
  {
    static const std::string none;
    return m_name ? *m_name : none;
  }
  operator const std::string&() const noexcept { return str(); }

private:
  std::unique_ptr<std::string> m_name;
};

struct StateNode {
  unsigned int id = 0;
  unsigned int physicalId = 0;
  unsigned int layerId = 0;
  NodeName name;
  double weight = 1.0; // as entered

  StateNode(unsigned int id = 0) : id(id), physicalId(id) {}

  StateNode(unsigned int id, unsigned int physicalId) : id(id), physicalId(physicalId) {}

  StateNode(unsigned int id, unsigned int physicalId, std::string name) : id(id), physicalId(physicalId), name(std::move(name)) {}
};

struct PhysNode {
  unsigned int physId = 0;
  // Whether the weight was given, as in a *Vertices record. Only then does it
  // replace a weight already set on the state node.
  bool hasWeight = false;
  double weight = 1.0;

  explicit PhysNode(unsigned int physId) : physId(physId) {}
};

} // namespace infomap

#endif // STATE_NODE_H_
