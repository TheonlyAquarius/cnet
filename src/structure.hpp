#pragma once
#include "db.hpp"
#include <map>
#include <string>
#include <vector>
#include <cstddef>
namespace cnet::structure {
// Sparse, role-labelled motifs; node identities only in the separate lexical channel.
struct Feature { unsigned count=0; std::vector<std::string> witnesses; };
using Features=std::map<std::string,Feature>;
struct Profile { Features direct, roles, bridges, lexical, shapes; std::map<std::string,std::vector<uint32_t>> groups; bool truncated=false; };
struct Comparison { double direct=0, roles=0, bridges=0, lexical=0, shapes=0, score=0; bool evidence=false, exact_star=false, exact_decidable=false; };
Profile extract(const IndexDB&,uint32_t a,uint32_t b,float min_weight=0,size_t edge_cap=96,const std::vector<uint16_t>& relations={},bool explain=false);
Comparison compare(const Profile&,const Profile&);
}
