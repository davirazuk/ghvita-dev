#include "json.h"
#include <stdint.h>
int LLVMFuzzerTestOneInput(const uint8_t*d,size_t n){char*t=__builtin_malloc(n+1);__builtin_memcpy(t,d,n);t[n]=0;Json*j=json_parse(t,n);char b[40];json_str(json_path(j,"a.b"),"",b,40);json_num(json_get(j,"a"),0);json_free(j);__builtin_free(t);return 0;}
