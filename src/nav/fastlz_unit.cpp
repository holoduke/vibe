// FastLZ (MIT; it comes with Recast's demo): the TileCache layers' compressor (nav_build.cpp). The project builds no C,
// so its C file is compiled here as C++ with C names - the names its header declares.
extern "C" {
#include "fastlz.c"
}
