#include "structure.hpp"
#include "common.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>
namespace cnet::structure {
namespace {
struct Leg {uint32_t neighbor;uint16_t rel;bool out;};
std::string label(const IndexDB& db,const Leg& e){return std::string(e.out?">":"<")+std::string(db.rel_name(e.rel));}
void add(Features& f,const std::string& k,const std::string& witness){auto& x=f[k];++x.count;if(!witness.empty()&&x.witnesses.size()<4)x.witnesses.push_back(witness);}
std::string edge(const IndexDB& db,uint32_t u,const Leg& l){return std::string(db.node_uri(u))+" "+label(db,l)+" "+std::string(db.node_uri(l.neighbor));}
bool allowed(uint16_t r,const std::vector<uint16_t>& rs){return rs.empty()||std::find(rs.begin(),rs.end(),r)!=rs.end();}
std::vector<Leg> legs(const IndexDB& db,uint32_t u,uint32_t other,float min,size_t cap,const std::vector<uint16_t>& rs,Profile& p){
 std::vector<Leg> result; std::set<std::tuple<uint32_t,uint16_t,bool>> seen;
 for(bool out:{true,false}){size_t kept=0;for(const auto& e:out?db.out_edges(u):db.in_edges(u)){
  if(!std::isfinite(e.weight)||e.weight<min||!allowed(e.rel_id,rs))continue;
  if(e.target==u||e.target==other)continue; // root-to-root is a separate channel
  if(concept_lang(db.node_uri(e.target))!=concept_lang(db.node_uri(u)))continue;
  if(!seen.emplace(e.target,e.rel_id,out).second)continue;
  if(kept==cap){p.truncated=true;break;} ++kept;
  Leg l{e.target,e.rel_id,out};result.push_back(l);
 }}return result;
}
double jac(const Features& a,const Features& b){auto i=a.begin(),j=b.begin();double n=0,d=0;while(i!=a.end()||j!=b.end()){
 if(j==b.end()||(i!=a.end()&&i->first<j->first)){d+=std::log1p(i++->second.count);}
 else if(i==a.end()||j->first<i->first){d+=std::log1p(j++->second.count);}
 else{double x=std::log1p(i++->second.count),y=std::log1p(j++->second.count);n+=std::min(x,y);d+=std::max(x,y);}}
 return d? n/d:0; // absent evidence never earns credit
}
}
Profile extract(const IndexDB& db,uint32_t a,uint32_t b,float min,size_t cap,const std::vector<uint16_t>& rs,bool explain){
 Profile p;std::set<std::pair<uint16_t,bool>> direct;
 for(bool out:{true,false})for(const auto& e:out?db.out_edges(a):db.in_edges(a))if(e.target==b&&std::isfinite(e.weight)&&e.weight>=min&&allowed(e.rel_id,rs)&&direct.emplace(e.rel_id,out).second){Leg l{b,e.rel_id,out};add(p.direct,label(db,l),explain?edge(db,a,l):"");}
 auto A=legs(db,a,b,min,cap,rs,p),B=legs(db,b,a,min,cap,rs,p);
 for(bool first:{true,false})for(const auto& l:first?A:B){auto u=first?a:b;auto k=std::string(first?"A:":"B:")+label(db,l);auto w=explain?edge(db,u,l):"";add(p.roles,k,w);add(p.lexical,k+":"+std::string(db.node_uri(l.neighbor)),w);}
 // One signature per distinct neighbor, retaining all labelled incidences to both roots.
 std::map<uint32_t,std::vector<std::string>> incident;
 for(bool first:{true,false})for(const auto& l:first?A:B)incident[l.neighbor].push_back(std::string(first?"A:":"B:")+label(db,l));
 for(auto& [id,labels]:incident){std::sort(labels.begin(),labels.end());std::string key;for(const auto& l:labels){if(!key.empty())key+='|';key+=l;}add(p.shapes,key,explain?std::string(db.node_uri(id)):"");if(explain)p.groups[key].push_back(id);}
 std::multimap<uint32_t,Leg> by_neighbor;for(auto l:B)by_neighbor.emplace(l.neighbor,l);
 for(auto l:A){auto [i,j]=by_neighbor.equal_range(l.neighbor);for(;i!=j;++i){auto r=i->second;add(p.bridges,label(db,l)+"|"+label(db,r),explain?edge(db,a,l)+" ; "+edge(db,b,r):"");}}
 return p;
}
Comparison compare(const Profile& a,const Profile& b){Comparison c;c.direct=jac(a.direct,b.direct);c.roles=jac(a.roles,b.roles);c.bridges=jac(a.bridges,b.bridges);c.lexical=jac(a.lexical,b.lexical);c.shapes=jac(a.shapes,b.shapes);c.evidence=!a.roles.empty()&&!b.roles.empty();
 // Experimental fixed weights, not a calibrated probability; lexical overlap reported separately.
 c.score=.15*c.direct+.25*c.roles+.25*c.bridges+.35*c.shapes;
 auto same=[](const Features& x,const Features& y){if(x.size()!=y.size())return false;auto j=y.begin();for(const auto& [k,v]:x){if(k!=j->first||v.count!=j->second.count)return false;++j;}return true;};
 c.exact_decidable=!a.truncated&&!b.truncated;
 c.exact_star=c.exact_decidable&&same(a.direct,b.direct)&&same(a.shapes,b.shapes);return c;}
}
