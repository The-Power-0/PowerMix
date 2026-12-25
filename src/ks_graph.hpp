#pragma once
#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <vector>
namespace pm {
// Filter nodes and external pins are separate vertices. Internal nodes are
// conservatively collapsed: branching can produce ambiguity, never a tie-break.
struct KsVertex {
    size_t filter{};
    uint32_t index{};
    bool external{};
    auto operator<=>(const KsVertex&) const = default;
};
using KsGraph=std::map<KsVertex,std::set<KsVertex>>;
inline void ks_edge(KsGraph& g,KsVertex from,KsVertex to){g[from].insert(to);}
inline std::set<KsVertex> ks_reachable(const KsGraph& g,const std::set<KsVertex>& roots,bool reverse){
    KsGraph inverse;
    if(reverse)for(const auto& [from,tos]:g)for(auto to:tos)ks_edge(inverse,to,from);
    const auto& edges=reverse?inverse:g;
    std::set<KsVertex> seen=roots;
    std::vector<KsVertex> queue(roots.begin(),roots.end());
    for(size_t i=0;i<queue.size();++i){
        auto it=edges.find(queue[i]);if(it==edges.end())continue;
        for(auto to:it->second)if(seen.insert(to).second)queue.push_back(to);
    }
    return seen;
}
inline std::vector<unsigned> ks_probe_frames(){return {24,48,72,96,120,144,192,240,480};}
}
