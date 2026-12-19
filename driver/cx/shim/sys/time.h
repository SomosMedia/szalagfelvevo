#ifndef SHIM_SYS_TIME
#define SHIM_SYS_TIME
struct timeval { long tv_sec; long tv_usec; };
struct timespec { long tv_sec; long tv_nsec; };
#endif
