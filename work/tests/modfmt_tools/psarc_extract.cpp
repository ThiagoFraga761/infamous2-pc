/* modfmt_game.sh: lists / extracts one file of a PSARC with the toolkit's own reader (runtime/ppu/ppu_fs_modfmt.h).
 *   psarc_extract <archive>                  names of the .xpps files
 *   psarc_extract <archive> <name> <out>     one file out */
#include <stdint.h>
#include <zlib.h>
extern "C" const char* ppu_vfs_root = ".";
extern "C" int stbi_zlib_decode_buffer(char* o, int olen, const char* in, int ilen){ uLongf n=(uLongf)olen; return uncompress((Bytef*)o,&n,(const Bytef*)in,(uLong)ilen)==Z_OK?(int)n:-1; }
#include "ppu_fs_modfmt.h"
int main(int c,char**v){ modfmt::Psarc p; if(!p.open(v[1])) {puts("open fail");return 1;}
 if(c==2){ for(uint32_t i=1;i<p.n;i++) if(modfmt::ends_i(p.names[i],".xpps")) printf("%s\n",p.names[i].c_str()); return 0;}
 int i=p.find(v[2]); if(i<0){puts("nf");return 1;} modfmt::Bytes d; p.entry(i,d); modfmt::write_all(v[3],d); printf("%zu bytes\n",d.size()); }
