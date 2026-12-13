// Offline harness for the original analogy entry point; no remote/index builder dependency.
#include "analogy_cmd.hpp"
#include <iostream>
using namespace cnet;
int main(int argc,char** argv){
 if(argc<3) return 2; IndexDB db; std::string err; if(!db.open(argv[1], &err)){std::cerr<<err<<'\n';return 1;} GlobalConfig g; AnalogyOptions o; o.format=OutputFormat::Json; o.target=argv[2];
 for(int i=3;i<argc;++i){std::string a=argv[i];if(a=="--compare" && i+1<argc){o.compare_pair=argv[++i];o.mode=AnalogyMode::Pair;}else if(a=="--candidate-budget" && i+1<argc)o.candidate_budget=std::stoi(argv[++i]);else if(a=="--edge-cap" && i+1<argc)o.edge_cap=std::stoi(argv[++i]);else if(a=="--include-senses")o.include_senses=true;else if(a=="--rel" && i+1<argc)o.rel_filter=argv[++i];else if(a=="--exact")o.include_senses=false;else if(a=="--pattern" && i+1<argc){o.pattern=argv[++i];o.mode=AnalogyMode::Subgraph;}else if(a=="--limit" && i+1<argc)o.limit=std::stoi(argv[++i]);else if(a=="--min-weight" && i+1<argc)o.min_weight=std::stof(argv[++i]);else if(a=="--define" && i+1<argc){if(!o.rules.parse_define(argv[++i],&err)){std::cerr<<err;return 2;}}else return 2;}
 return run_analogy_command(g,o,&db);
}
