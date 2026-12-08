#ifndef PORT_SETJMP_H
#define PORT_SETJMP_H
typedef unsigned int jmp_buf[6];   /* ebx esi edi ebp esp eip */
int setjmp(jmp_buf b) __attribute__((returns_twice));
void longjmp(jmp_buf b, int v) __attribute__((noreturn));
#endif
