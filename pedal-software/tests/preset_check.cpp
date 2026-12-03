// Loads each integration preset through the pedal software's JSON parser and checks lib nodes resolve.
#include "library_node.hpp"
#include <fstream>
#include <sstream>
#include <cstdio>
using namespace pedal;
int main(int argc, char** argv) {
  int bad = 0;
  for (int a = 1; a < argc; ++a) {
    std::ifstream f(argv[a]); std::stringstream ss; ss << f.rdbuf();
    Json j = Json::parse(ss.str());
    for (const auto& n : j["nodes"].items()) {
      if (n["type"].asString() != "lib") continue;
      std::string err; auto nd = createLibraryNode(n["id"].asString(), n["config"], &err);
      if (!nd) { std::printf("FAIL %s: %s\n", argv[a], err.c_str()); ++bad; continue; }
      for (const auto& m : n["params"].members()) if (nd->params().indexOf(m.first) < 0) { std::printf("FAIL %s: node %s has no param %s\n", argv[a], n["id"].asString().c_str(), m.first.c_str()); ++bad; }
    }
    std::printf("ok %s\n", argv[a]);
  }
  return bad ? 1 : 0;
}
