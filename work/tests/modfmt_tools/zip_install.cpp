/* modfmt_game.sh: installs a zip with modfmt.cpp's own install (the Mods tab's code path): zip_install <zip> <mods dir> */
#include "modfmt.h"
#include <cstdio>
int main(int c,char**v){ auto r=modfmt::zip_install(v[1],v[2],true); printf("%d %s | %s %d\n",r.ok,r.err.c_str(),r.folder.c_str(),r.files); return !r.ok; }
