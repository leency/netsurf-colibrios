/* tcc's Windows headers have no <strings.h>; elsewhere the system's. */
#ifndef _WIN32
#include_next <strings.h>
#else
#include <string.h>
int strcasecmp(const char*,const char*);
int strncasecmp(const char*,const char*,size_t);
#endif
