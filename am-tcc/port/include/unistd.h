#ifndef PORT_UNISTD_H
#define PORT_UNISTD_H
#include <stddef.h>
typedef int ssize_t;
typedef long off_t;
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
int close(int fd);
off_t lseek(int fd, off_t off, int whence);
int unlink(const char *path);
char *getcwd(char *buf, size_t n);
int execvp(const char *file, char *const argv[]);
#endif
