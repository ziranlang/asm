#ifndef ZIRAN_PORTABLE_MAPPING_INC
#define ZIRAN_PORTABLE_MAPPING_INC

/* Guest pages occupy [4 GiB, 8 GiB), above the text and
 * data ranges. The directory and its leaves each index ten page bits. A
 * nonzero tag reserves a page, even for PROT_NONE. Untouched pages read as
 * zero without committing a host buffer. Bit 8 marks a shared memfd page.
 * No guest value becomes a pointer. */
static int lower_mapping_prelude(Assembler *a) {
  const int files = a->portable->syscalls;
  return lower_emit(a, "#include <stdlib.h>\n#include <errno.h>\n"
                       "typedef unsigned long long MapAddr;\n"
                       "typedef struct {int fd;unsigned refs,view;MapAddr size,cursor;"
                       "unsigned char tail[4096];} MapFile;\n"
                       "typedef struct {MapFile *file[1024];MapAddr offset[1024];"
                       "unsigned char tag[1024];unsigned char "
                       "*page[1024];unsigned used;} MapLeaf;\n"
                       "static MapLeaf *map_dir[1024];static unsigned map_first;\n") &&
         lower_emit(a, "%s"
                       "static unsigned map_tag(unsigned i){MapLeaf *b=map_dir[i>>10];"
                       "return b?b->tag[i&1023]:0;}\n",
                    files ? "static MapAddr shared_access(unsigned,unsigned,int,MapAddr);\n"
                            "static int map_file_drop(MapFile *);\n"
                            "static unsigned char *map_file_load(MapLeaf *,unsigned);\n"
                          : "") &&
         lower_emit(
             a, "static void map_release(unsigned i,unsigned end){for(;i<end;++i){"
                "MapLeaf *b=map_dir[i>>10];unsigned j=i&1023;"
                "if(b&&b->tag[j]){%sfree(b->page[j]);b->page[j]=0;b->tag[j]=0;"
                "if(!--b->used){free(b);map_dir[i>>10]=0;}"
                "if(i<map_first)map_first=i;}}}\n"
                "static MapAddr guest_munmap(MapAddr p,MapAddr n){unsigned i;"
                "if(!n||(p&4095)||p<4294967296ULL||p>=8589934592ULL||n>8589934592ULL-p)"
                "return 0ULL-EINVAL;\n",
             files ? "if(b->file[j]){map_file_drop(b->file[j]);b->file[j]=0;}" : "") &&
         lower_emit(
             a,
             "i=(unsigned)p>>12;map_release(i,i+(unsigned)((n+4095)>>12));return 0;}\n"
             "static MapAddr guest_mmap(MapAddr hint,MapAddr n,MapAddr prot,MapAddr "
             "flags,"
             "MapAddr fd,MapAddr off){unsigned start,i,count;"
             "(void)hint;(void)fd;"
             "if(!n||off||flags!=34||prot>3)return 0ULL-EINVAL;"
             "if(n>4294967296ULL)return 0ULL-ENOMEM;"
             "count=(unsigned)((n+4095)>>12);start=map_first;\n") &&
         /* Hints and the file descriptor are ignored for non-fixed anonymous
          * mappings. Find a free run before changing any page's ownership. */
         lower_emit(
             a, "for(i=start;i<1048576&&i-start<count;++i)if(map_tag(i))start=i+1;"
                "if(i-start<count)return 0ULL-ENOMEM;"
                "for(i=start;i<start+count;++i){MapLeaf *b=map_dir[i>>10];"
                "if(!b){b=calloc(1,sizeof(MapLeaf));if(!b){map_release(start,i);return "
                "0ULL-ENOMEM;}"
                "map_dir[i>>10]=b;}b->tag[i&1023]=(unsigned char)(4|prot);++b->used;}"
                "if(start==map_first)map_first=i;return "
                "4294967296ULL+((MapAddr)start<<12);}\n") &&
         lower_emit(
             a,
             "static int map_span(MapAddr p,MapAddr n,int store){unsigned i,last;"
             "if(!n||p<4294967296ULL||p>=8589934592ULL||n>8589934592ULL-p)return 0;"
             "last=(unsigned)(p+n-1)>>12;for(i=(unsigned)p>>12;i<=last;++i)"
             "{unsigned tag=map_tag(i);if(!(tag&(store?2:1)))return 0;"
             "if(tag&8){MapLeaf *b=map_dir[i>>10];unsigned j=i&1023;"
             "if(b->offset[j]>=b->file[j]->size)return 0;}}return 1;}\n") &&
         lower_emit(a,
             "static MapAddr map_access(MapAddr p,unsigned span,int store,MapAddr val){"
             "MapAddr out=0;unsigned i;if(!map_span(p,span,store))abort();\n") &&
         lower_emit(
             a, "for(i=0;i<span&&i<8;++i){unsigned k=(unsigned)(p+i),j=(k>>12)&1023;"
                "MapLeaf *b=map_dir[k>>22];unsigned char *data=b->page[j];%s",
             files ? "if(b->tag[j]&8){unsigned n=(span<8?span:8)-i;"
                     "if(n>4096-(k&4095))n=4096-(k&4095);"
                     "out|=shared_access(k,n,store,val>>(8*i))<<(8*i);i+=n-1;continue;}"
                     "if(!data&&b->file[j])data=map_file_load(b,j);" : "") &&
         lower_emit(a,
                "if(store){if(!data){data=calloc(4096,1);if(!data)abort();b->page[j]="
                "data;}"
                "data[k&4095]=(unsigned char)(val>>(8*i));}"
                "else if(data)out|=(MapAddr)data[k&4095]<<(8*i);}return out;}\n");
}
#endif
