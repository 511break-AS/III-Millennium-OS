#ifndef PORT_MATH_H
#define PORT_MATH_H
double ldexp(double x, int e);
long double ldexpl(long double x, int e);
double frexp(double x, int *e);
double fabs(double x);
#define HUGE_VAL (__builtin_inf())
#endif
