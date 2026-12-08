#ifndef PORT_SYS_STAT_H
#define PORT_SYS_STAT_H
struct stat { unsigned int st_mode; unsigned int st_size; };
int stat(const char *path, struct stat *st);
#define S_ISDIR(m) (((m) & 0170000) == 0040000)
#define S_ISREG(m) (((m) & 0170000) == 0100000)
#endif
