#include "cook.h"
#include <iostream>
using namespace mc2::canopy;
int main(int argc,char** argv) try {
    tool::require(argc>=5 && argc%2==1,"usage: canopy_cook NEW_MOD_DIR TEXTURE_DIR PROFILE TREE.glb [PROFILE TREE.glb ...]");
    std::vector<std::pair<unsigned,tool::fs::path>> inputs;
    for (int i=3;i<argc;i+=2) {
        unsigned kind=0;
        while (kind<std::size(species) && species[kind].appearance!=argv[i]) ++kind;
        tool::require(kind<std::size(species),"unknown canopy profile");
        inputs.emplace_back(kind,argv[i+1]);
    }
    tool::cookProvider(argv[1],argv[2],inputs);
    return 0;
} catch (const std::exception& e) {
    std::cerr<<"canopy_cook: "<<e.what()<<'\n';
    return 1;
}
