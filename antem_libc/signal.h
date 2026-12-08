// Third-Millennium Operating System - antem_libc: signals
// Copyright (C) 2026  Alberto Sanfelice
// GPL v2 license (see LICENSE.TXT)
//
// Signals, as on Unix (the kernel's SIGNALS section). A signal tells a
// process that something happened: Ctrl+C in its terminal (SIGINT), the
// terminal closed (SIGHUP), someone asks it to end (SIGTERM, the kill
// command), Ctrl+Z (SIGTSTP). Without a handler each does its default:
// most end the process (exit code 128 + the signal), SIGTSTP and SIGSTOP
// stop it, SIGCONT continues it, SIGCHLD does nothing.
//
// signal(sig, handler) catches it: the handler runs in the middle of
// whatever the program was doing, and when it returns the program goes on.
// Keep handlers short: set a flag and let the main loop act on it (a
// dialog or a file save inside a handler could run in the middle of the
// same code). SIG_IGN ignores the signal, SIG_DFL goes back to the
// default. SIGKILL and SIGSTOP cannot be caught or ignored. A program
// starts with every signal at its default.

#ifndef _ANTEM_SIGNAL_H
#define _ANTEM_SIGNAL_H

#define SIGHUP   1
#define SIGINT   2
#define SIGQUIT  3
#define SIGKILL  9
#define SIGUSR1  10
#define SIGSEGV  11
#define SIGUSR2  12
#define SIGPIPE  13
#define SIGALRM  14
#define SIGTERM  15
#define SIGCHLD  17
#define SIGCONT  18
#define SIGSTOP  19
#define SIGTSTP  20
#define SIGTTIN  21
#define SIGTTOU  22
#define SIGWINCH 28

typedef void (*sighandler_t)(int);
#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)1)
#define SIG_ERR ((sighandler_t)-1)

sighandler_t signal(int sig, sighandler_t handler);   // the previous one, SIG_ERR if refused
int kill(int pid, int sig);       // pid < 0: the process group -pid. 0 if sent
int raise(int sig);               // to ourselves

// waitpid's status for a child that stopped instead of ending
#define WAIT_STOPPED   0x10000
#define WIFSTOPPED(s)  (((s) & WAIT_STOPPED) != 0)
#define WSTOPSIG(s)    ((s) & 0xFF)

const char* signal_name(int sig); // "INT", "TERM"... ("" if unknown)
int signal_number(const char* name);   // "INT", "SIGINT" or "2": the number, -1 if unknown

#endif
