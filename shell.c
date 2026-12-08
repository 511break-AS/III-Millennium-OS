// Third-Millennium Operating System - The shell (shell.edxi)
// Copyright (C) 2026  Alberto Sanfelice

// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; version 2
// of the License.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program; if not, see
// <https://www.gnu.org/licenses/>.

// Built by ./build_apps.sh, then
// e2cp shell.edxi disk.img:/system/sys_apps/shell.edxi
//
// THE SHELL: the command interpreter, as on Linux. A terminal app like the
// others: it reads lines from its input and writes on its output. The
// terminal starts it and is its screen and keyboard.
// For every line:
//   - it splits it into words (quotes keep spaces together) and operators:
//     "|" connects a command's output to the next one's input, ";" puts
//     them in a row, "&&" runs the next only if the previous succeeded
//     (exit code 0), "&" runs the command line before it in the background
//   - the built-in commands (cd, pwd, exit, jobs, help) it runs itself:
//     they change the shell's own state
//   - the others are programs: "ls" is /system/sys_apps/commands/ls.edxi,
//     then /apps is tried (so "calculator" opens the calculator); a word
//     with "/" is a path
//   - "> file" sends the output to a file (emptied first), ">> file" to
//     its end, "< file" takes the input from a file
// Each command line is a process group (setpgid). The one in the
// foreground is named to the terminal's session (tcsetpgrp): Ctrl+C sends
// it SIGINT (by default it ends, exit code 130, and the rest of the line is
// skipped, as in bash); Ctrl+Z sends SIGTSTP and it stops: it becomes a
// job, "fg" brings it back to the foreground, "bg" lets it go on in the
// background (both send SIGCONT to its group). Background jobs read nothing
// from the terminal; when they finish or stop the shell says so before the
// next prompt. The shell itself ignores Ctrl+C and Ctrl+Z.
//
// "shell -l" is a login shell, as on Linux: before the first prompt it
// runs the lines of /system/profile (the console starts it this way at
// boot, and the profile holds "desktop").

#include "antem_libc/stdio.h"
#include "antem_libc/stdlib.h"
#include "antem_libc/unistd.h"
#include "antem_libc/string.h"
#include "antem_libc/fcntl.h"
#include "antem_libc/signal.h"

#define COMMANDS   "/system/sys_apps/commands/"
#define MAX_TOK    64
#define MAX_CMD    8              // commands in a pipeline
#define MAX_ARG    16
#define MAX_JOBS   16
#define INTERRUPTED 130           // 128 + SIGINT: ended by Ctrl+C

static void say(int fd, const char* s) { write(fd, s, strlen(s)); }

static int tty = 0;               // our output is the terminal (colours)

// ----------------------------------------------------------------------------
// THE LINE IN WORDS AND OPERATORS
// ----------------------------------------------------------------------------
#define T_WORD   0
#define T_PIPE   1                // |
#define T_SEMI   2                // ;
#define T_AND    3                // &&
#define T_OUT    4                // >   (the file name is the next word)
#define T_APP    5                // >>
#define T_IN     6                // <
#define T_BG     7                // &   (also ends a command line, like ;)

static char  text[1024];          // the words, one after another
static char* tok[MAX_TOK];
static int   kind[MAX_TOK];
static int   ntok;

// 0 if fine, -1 with a message on errors
static int split(const char* l) {
    int k = 0, i = 0;
    ntok = 0;
    while (l[i]) {
        while (l[i] == ' ' || l[i] == '\t') i++;
        if (!l[i]) break;
        if (ntok >= MAX_TOK) { say(2, "shell: line too long\n"); return -1; }
        if (l[i] == '|') { kind[ntok] = T_PIPE; tok[ntok++] = 0; i++; continue; }
        if (l[i] == ';') { kind[ntok] = T_SEMI; tok[ntok++] = 0; i++; continue; }
        if (l[i] == '&' && l[i + 1] == '&') { kind[ntok] = T_AND; tok[ntok++] = 0; i += 2; continue; }
        if (l[i] == '&') { kind[ntok] = T_BG; tok[ntok++] = 0; i++; continue; }
        if (l[i] == '>' && l[i + 1] == '>') { kind[ntok] = T_APP; tok[ntok++] = 0; i += 2; continue; }
        if (l[i] == '>') { kind[ntok] = T_OUT; tok[ntok++] = 0; i++; continue; }
        if (l[i] == '<') { kind[ntok] = T_IN;  tok[ntok++] = 0; i++; continue; }
        // A word: up to a space or an operator; quotes keep together what
        // is between them
        kind[ntok] = T_WORD;
        tok[ntok++] = &text[k];
        while (l[i] && l[i] != ' ' && l[i] != '\t' && l[i] != '|' &&
               l[i] != ';' && l[i] != '&' && l[i] != '<' && l[i] != '>') {
            if (l[i] == '"') {
                i++;
                while (l[i] && l[i] != '"' && k < (int)sizeof(text) - 2) text[k++] = l[i++];
                if (l[i] != '"') { say(2, "shell: unclosed quotes\n"); return -1; }
                i++;
            } else if (k < (int)sizeof(text) - 2) {
                text[k++] = l[i++];
            } else i++;
        }
        text[k++] = '\0';
    }
    return 0;
}

// ----------------------------------------------------------------------------
// BACKGROUND JOBS
// ----------------------------------------------------------------------------
typedef struct {
    int used, number;
    int pids[MAX_CMD], n, left;   // the processes (0 once collected), how many still there
    int group;                    // their process group
    int stopped;                  // Ctrl+Z, or SIGSTOP
    int status;                   // the last one's exit code
    char what[80];                // the command, for messages
} job_t;

static job_t jobs[MAX_JOBS];

static void say_num(int fd, int n) { char b[12]; itoa(n, b, 10); say(fd, b); }

static void job_line(int fd, job_t* j, const char* state) {
    say(fd, "["); say_num(fd, j->number); say(fd, "] ");
    say(fd, state); say(fd, "  "); say(fd, j->what); say(fd, "\n");
}

static job_t* job_of(int pid) {
    for (int j = 0; j < MAX_JOBS; j++) {
        if (!jobs[j].used) continue;
        for (int k = 0; k < jobs[j].n; k++) if (jobs[j].pids[k] == pid) return &jobs[j];
    }
    return 0;
}

// Collects every child that finished or stopped: a job whose processes all
// ended is reported and forgotten, a job that stopped is reported once
static void reap(void) {
    int st, pid;
    while ((pid = waitpid_nohang(-1, &st)) > 0) {
        job_t* j = job_of(pid);
        if (!j) continue;
        if (WIFSTOPPED(st)) {
            if (!j->stopped) { j->stopped = 1; job_line(1, j, "Stopped"); }
            continue;
        }
        for (int k = 0; k < j->n; k++) {
            if (j->pids[k] != pid) continue;
            j->pids[k] = 0;
            j->left--;
            if (k == j->n - 1) j->status = st;
        }
        if (j->left == 0) {
            job_line(1, j, j->status == 0 ? "Done" : "Exit");
            j->used = 0;
        }
    }
}

static job_t* job_new(void) {
    int number = 1;
    for (int again = 1; again; ) {          // the smallest number not in use
        again = 0;
        for (int j = 0; j < MAX_JOBS; j++) if (jobs[j].used && jobs[j].number == number) { number++; again = 1; }
    }
    for (int j = 0; j < MAX_JOBS; j++)
        if (!jobs[j].used) {
            jobs[j].used = 1; jobs[j].number = number;
            jobs[j].n = jobs[j].left = 0; jobs[j].stopped = 0; jobs[j].status = 0;
            jobs[j].what[0] = '\0';
            return &jobs[j];
        }
    return 0;
}

// The job named by "%2" or "2", or the newest one
static job_t* job_find(int argc, char** argv) {
    job_t* best = 0;
    if (argc > 1) {
        const char* a = argv[1];
        if (*a == '%') a++;
        int n = atoi(a);
        for (int j = 0; j < MAX_JOBS; j++) if (jobs[j].used && jobs[j].number == n) return &jobs[j];
        return 0;
    }
    for (int j = 0; j < MAX_JOBS; j++)
        if (jobs[j].used && (!best || jobs[j].number > best->number)) best = &jobs[j];
    return best;
}

// Waits for a command line in the foreground (its group gets Ctrl+C and
// Ctrl+Z). It ends: its exit code. It stops: it becomes a stopped job,
// and the line goes no further.
static int wait_foreground(int* pid, int n, int group, const char* what) {
    int status = 0;
    if (group) tcsetpgrp(group);
    for (int c = 0; c < n; c++) {
        if (pid[c] <= 0) continue;
        int s = 127;
        waitpid(pid[c], &s);
        if (WIFSTOPPED(s)) {
            job_t* j = job_new();
            if (j) {
                for (int k = c; k < n; k++) if (pid[k] > 0) { j->pids[j->n++] = pid[k]; j->left++; }
                j->group = group;
                j->stopped = 1;
                strcpy(j->what, what);
                say(1, "\033[z");          // a new line only if the current one is not empty
                job_line(1, j, "Stopped");
            }
            tcsetpgrp(0);
            return 128 + WSTOPSIG(s);
        }
        status = s;
        if (s == INTERRUPTED) {                   // the whole group got Ctrl+C
            for (int k = c + 1; k < n; k++) if (pid[k] > 0) waitpid(pid[k], &s);
            break;
        }
    }
    tcsetpgrp(0);
    return status;
}

// ----------------------------------------------------------------------------
// PROGRAMS
// ----------------------------------------------------------------------------
static int exists(const char* path) {
    uint32_t size = 0;
    char c;
    return load_file_part(path, &c, 0, 1, &size) >= 0;
}

static void join3(char* dst, const char* a, const char* b, const char* c) {
    int k = 0;
    for (const char* p = a; p && *p && k < 126; p++) dst[k++] = *p;
    for (const char* p = b; p && *p && k < 126; p++) dst[k++] = *p;
    for (const char* p = c; p && *p && k < 126; p++) dst[k++] = *p;
    dst[k] = '\0';
}

static int ends_with(const char* s, const char* end) {
    int a = strlen(s), b = strlen(end);
    return a >= b && strcmp(s + a - b, end) == 0;
}

// Where the program of command name is: 1 if found
static int find(const char* name, char* path) {
    if (strchr(name, '/')) {                     // a path
        join3(path, name, ends_with(name, ".edxi") ? 0 : ".edxi", 0);
        if (exists(path)) return 1;
        join3(path, name, 0, 0);
        return exists(path);
    }
    join3(path, COMMANDS, name, ".edxi");
    if (exists(path)) return 1;
    join3(path, "/apps/", name, ".edxi");
    return exists(path);
}

// The command line given to the program: words with spaces go back
// between quotes
static void command_line(char** argv, int argc, char* out, int max) {
    int k = 0;
    for (int a = 0; a < argc; a++) {
        if (a && k < max - 1) out[k++] = ' ';
        int quote = strchr(argv[a], ' ') != 0;
        if (quote && k < max - 1) out[k++] = '"';
        for (const char* p = argv[a]; *p && k < max - 2; p++) out[k++] = *p;
        if (quote && k < max - 1) out[k++] = '"';
    }
    out[k] = '\0';
}

// ----------------------------------------------------------------------------
// BUILT-IN COMMANDS
// ----------------------------------------------------------------------------
// The summary of a command from its manual page (/system/man/NAME): what
// follows " - " on the line after "NAME", without "(built into the shell)"
static void man_summary(const char* name, char* out, int max) {
    static char buf[512];
    char path[96];
    out[0] = '\0';
    join3(path, "/system/man/", name, 0);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    char* p = strstr(buf, "NAME\n");
    char* d = p ? strstr(p, " - ") : 0;
    if (!d) return;
    d += 3;
    int k = 0;
    while (d[k] && d[k] != '\n' && d[k] != '(' && k < max - 1) { out[k] = d[k]; k++; }
    while (k > 0 && out[k - 1] == ' ') k--;
    out[k] = '\0';
}

static void help_line(int out, const char* name) {
    char sum[80];
    man_summary(name, sum, sizeof(sum));
    say(out, "  ");
    say(out, name);
    for (int k = strlen(name); k < 11; k++) say(out, " ");
    say(out, sum);
    say(out, "\n");
}

// help: every command with one line about it, then where to learn more
static void help(int out) {
    static const char* inside[] = { "bg", "cd", "exit", "fg", "help", "jobs", "pwd", 0 };
    say(out, "Built into the shell:\n");
    for (int i = 0; inside[i]; i++) help_line(out, inside[i]);
    say(out, "Programs (" COMMANDS "):\n");
    static char names[64][64];
    int n = list_dir(COMMANDS, &names[0][0], 64, 64);
    for (int i = 0; i < n; i++)                       // without ".edxi"
        if (ends_with(names[i], ".edxi")) names[i][strlen(names[i]) - 5] = '\0';
    for (int i = 1; i < n; i++) {                     // alphabetical order
        char t[64];
        strcpy(t, names[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], t) > 0) { strcpy(names[j + 1], names[j]); j--; }
        strcpy(names[j + 1], t);
    }
    for (int i = 0; i < n; i++) help_line(out, names[i]);
    say(out, "The apps in /apps start by name too (note, calculator...).\n");
    say(out, "Operators: | ; && & > >> <      Keys: Ctrl+C, Ctrl+Z, Page Up/Down\n");
    say(out, "man NAME tells everything about one of them; man shell, man terminal\n");
    say(out, "and man signals explain the rest.\n");
}

// out: where they write (1, or a file with a redirection)
static int builtin(char** argv, int argc, int* status, int out) {
    if (strcmp(argv[0], "cd") == 0) {
        const char* where = (argc > 1) ? argv[1] : "/";
        if (chdir(where) != 0) {
            say(2, "cd: "); say(2, where); say(2, ": no such folder\n");
            *status = 1;
        } else *status = 0;
        return 1;
    }
    if (strcmp(argv[0], "pwd") == 0) {
        char cwd[128];
        getcwd(cwd, sizeof(cwd));
        say(out, cwd); say(out, "\n");
        *status = 0;
        return 1;
    }
    if (strcmp(argv[0], "exit") == 0) {
        exit(argc > 1 ? atoi(argv[1]) : 0);
    }
    if (strcmp(argv[0], "jobs") == 0) {
        for (int j = 0; j < MAX_JOBS; j++)
            if (jobs[j].used) job_line(out, &jobs[j], jobs[j].stopped ? "Stopped" : "Running");
        *status = 0;
        return 1;
    }
    if (strcmp(argv[0], "fg") == 0 || strcmp(argv[0], "bg") == 0) {
        job_t* j = job_find(argc, argv);
        if (!j) { say(2, argv[0]); say(2, ": no such job\n"); *status = 1; return 1; }
        if (argv[0][0] == 'b') {                  // bg: it goes on in the background
            j->stopped = 0;
            kill(-j->group, SIGCONT);
            say(out, "["); say_num(out, j->number); say(out, "] "); say(out, j->what); say(out, " &\n");
            *status = 0;
            return 1;
        }
        // fg: it leaves the job list and is waited for as any command line
        int pids[MAX_CMD], n = 0, group = j->group;
        char what[80];
        for (int k = 0; k < j->n; k++) if (j->pids[k] > 0) pids[n++] = j->pids[k];
        strcpy(what, j->what);
        j->used = 0;
        say(out, what); say(out, "\n");
        tcsetpgrp(group);
        kill(-group, SIGCONT);
        *status = wait_foreground(pids, n, group, what);
        return 1;
    }
    if (strcmp(argv[0], "help") == 0) {
        help(out);
        *status = 0;
        return 1;
    }
    return 0;
}

// ----------------------------------------------------------------------------
// A PIPELINE: from tok[a] to tok[b-1], commands separated by "|". In the
// background (bg) it is started and left running; otherwise the shell waits
// for it. Returns the last command's exit code.
// ----------------------------------------------------------------------------
static int run_pipeline(int a, int b, int bg) {
    char* argv[MAX_CMD][MAX_ARG + 1];
    int argc[MAX_CMD];
    // Each command's redirections: the file and how to open it
    const char* red_in[MAX_CMD];
    const char* red_out[MAX_CMD];
    int red_app[MAX_CMD];
    int ncmd = 0;
    argc[0] = 0;
    red_in[0] = red_out[0] = 0; red_app[0] = 0;
    for (int i = a; i < b; i++) {
        if (kind[i] == T_PIPE) {
            if (argc[ncmd] == 0 || ncmd + 1 >= MAX_CMD) { say(2, "shell: pipe without a command\n"); return 2; }
            ncmd++;
            argc[ncmd] = 0;
            red_in[ncmd] = red_out[ncmd] = 0; red_app[ncmd] = 0;
            continue;
        }
        if (kind[i] == T_OUT || kind[i] == T_APP || kind[i] == T_IN) {
            if (i + 1 >= b || kind[i + 1] != T_WORD) { say(2, "shell: missing file name\n"); return 2; }
            if (kind[i] == T_IN) red_in[ncmd] = tok[i + 1];
            else { red_out[ncmd] = tok[i + 1]; red_app[ncmd] = (kind[i] == T_APP); }
            i++;
            continue;
        }
        if (argc[ncmd] < MAX_ARG) argv[ncmd][argc[ncmd]++] = tok[i];
    }
    if (argc[ncmd] == 0) {
        if (ncmd == 0) return 0;                  // an empty line
        say(2, "shell: pipe without a command\n");
        return 2;
    }
    ncmd++;
    for (int c = 0; c < ncmd; c++) argv[c][argc[c]] = 0;

    // The redirection files are opened before anything starts
    int f_in[MAX_CMD], f_out[MAX_CMD];
    for (int c = 0; c < ncmd; c++) {
        f_in[c] = f_out[c] = -1;
        if (red_in[c] && (f_in[c] = open(red_in[c], O_RDONLY)) < 0) {
            say(2, red_in[c]); say(2, ": no such file\n");
            f_in[c] = -1;
            for (int k = 0; k <= c; k++) { if (f_in[k] >= 0) close(f_in[k]); if (f_out[k] >= 0) close(f_out[k]); }
            return 1;
        }
        if (red_out[c]) {
            f_out[c] = open(red_out[c], O_WRONLY | O_CREAT | (red_app[c] ? O_APPEND : O_TRUNC));
            if (f_out[c] < 0) {
                say(2, red_out[c]); say(2, ": cannot write\n");
                for (int k = 0; k <= c; k++) { if (f_in[k] >= 0) close(f_in[k]); if (f_out[k] >= 0) close(f_out[k]); }
                return 1;
            }
        }
    }

    // A built-in command on its own: the shell does it
    int status = 0;
    if (ncmd == 1 && builtin(argv[0], argc[0], &status, f_out[0] >= 0 ? f_out[0] : 1)) {
        if (f_in[0] >= 0) close(f_in[0]);
        if (f_out[0] >= 0) close(f_out[0]);
        return status;
    }

    // Before starting anything, check they are all there
    char path[MAX_CMD][128];
    for (int c = 0; c < ncmd; c++) {
        if (!find(argv[c][0], path[c])) {
            say(2, argv[c][0]); say(2, ": command not found\n");
            for (int k = 0; k < ncmd; k++) { if (f_in[k] >= 0) close(f_in[k]); if (f_out[k] >= 0) close(f_out[k]); }
            return 127;
        }
    }

    // A background job reads nothing from the terminal: its input is a pipe
    // with no writer, so it reads the end at once
    int input = -1;                               // -1: the same as the shell's
    if (bg) {
        int e[2];
        if (pipe(e) == 0) { close(e[1]); input = e[0]; }
    }

    // Each command reads from the one before and writes into the one after;
    // the first reads our input, the last writes on our output. They all go
    // in one group, named after the first.
    int pid[MAX_CMD], group = 0;
    for (int c = 0; c < ncmd; c++) {
        int t[2] = { -1, -1 };
        if (c < ncmd - 1 && pipe(t) < 0) { say(2, "shell: out of pipes\n"); ncmd = c; break; }
        char cmd[512];
        command_line(argv[c], argc[c], cmd, sizeof(cmd));
        // A redirection wins over the pipe, as on Linux
        int in  = (f_in[c]  >= 0) ? f_in[c]  : input;
        int out = (f_out[c] >= 0) ? f_out[c] : t[1];
        // A text file (not a program: no EDXI header) is a script: a shell
        // runs it, as #! does on Unix
        const char* run = path[c];
        char head[4] = { 0, 0, 0, 0 };
        int hf = open(path[c], O_RDONLY);
        if (hf >= 0) { read(hf, head, 4); close(hf); }
        if (memcmp(head, "EDXI", 4) != 0) {
            char sc[512];
            strcpy(sc, "shell ");
            if (strlen(cmd) < sizeof(sc) - 7) strcat(sc, cmd);
            strcpy(cmd, sc);
            run = "/system/sys_apps/shell.edxi";
        }
        pid[c] = spawn(run, cmd, in, out, -1);
        if (pid[c] > 0) {
            if (!group) group = pid[c];
            setpgid(pid[c], group);
        }
        if (f_in[c] >= 0) close(f_in[c]);
        if (f_out[c] >= 0) close(f_out[c]);
        if (pid[c] < 0) { say(2, argv[c][0]); say(2, ": does not start\n"); }
        // The ends given to the child are closed here: otherwise the reader
        // would never see the end of the stream
        if (input >= 0) close(input);
        if (t[1] >= 0) close(t[1]);
        input = t[0];
    }
    if (input >= 0) close(input);

    // The command line in words, for job messages
    char what[80];
    what[0] = '\0';
    for (int c = 0; c < ncmd; c++) {
        if (c && strlen(what) < 60) strcat(what, " | ");
        if (strlen(what) + strlen(argv[c][0]) < 70) strcat(what, argv[c][0]);
    }

    if (bg) {
        job_t* j = job_new();
        if (j) {
            for (int c = 0; c < ncmd; c++) if (pid[c] > 0) { j->pids[j->n++] = pid[c]; j->left++; }
            j->group = group;
            strcpy(j->what, what);
            say(1, "["); say_num(1, j->number); say(1, "] "); say_num(1, group); say(1, "\n");
            if (j->n == 0) j->used = 0;
        }
        return 0;
    }
    return wait_foreground(pid, ncmd, group, what);
}

// A whole line: pipelines separated by ";", "&&" and "&". Its status is
// the last command's (a script's exit code)
static int last_status = 0;
static void run_line(const char* l) {
    if (split(l) < 0) { last_status = 2; return; }
    int status = 0, from = 0, skip = 0;
    for (int i = 0; i <= ntok; i++) {
        if (i < ntok && kind[i] != T_SEMI && kind[i] != T_AND && kind[i] != T_BG) continue;
        int bg = (i < ntok && kind[i] == T_BG);
        if (!skip && i > from) status = run_pipeline(from, i, bg);
        // Ctrl+C (or Ctrl+Z) stops the whole line, as in bash
        last_status = status;
        if (status == INTERRUPTED || status == 128 + SIGTSTP || status == 128 + SIGSTOP) return;
        // After "&&" the next one runs only if this one succeeded
        skip = (i < ntok && kind[i] == T_AND && status != 0);
        from = i + 1;
    }
}

// A script, and the profile: one command per line; empty lines and "#"
// lines are skipped. 0 if the file could not be read.
#define PROFILE "/system/profile"
static int run_file(const char* path) {
    static char buf[8192];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = 0, got;
    while (n < (int)sizeof(buf) - 1 && (got = read(fd, buf + n, sizeof(buf) - 1 - n)) > 0)
        n += got;
    close(fd);
    buf[n] = '\0';
    char* r = buf;
    while (*r) {
        char* end = r;
        while (*end && *end != '\n') end++;
        char after = *end;
        *end = '\0';
        while (*r == ' ') r++;
        if (*r && *r != '#') run_line(r);
        if (!after) break;
        r = end + 1;
    }
    return 1;
}
static void profile(void) { run_file(PROFILE); }   // no profile: that is fine

int main(int argc, char** argv) {
    tty = isatty(1);
    // Ctrl+C and Ctrl+Z are for the command running, not for the shell
    signal(SIGINT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    // "shell FILE": runs FILE's lines, then exits with the last status (a
    // script, as "sh FILE" on Unix; a text file run as a command comes here)
    if (argc >= 2 && strcmp(argv[1], "-l") != 0) {
        if (!run_file(argv[1])) { say(2, argv[1]); say(2, ": cannot read the script\n"); return 127; }
        return last_status;
    }
    say(1, "III-Millennium OS - shell. Type help for the list of commands.\n");
    if (argc >= 2 && strcmp(argv[1], "-l") == 0) profile();
    char l[512];
    while (1) {
        reap();                           // background jobs that finished
        char cwd[128];
        getcwd(cwd, sizeof(cwd));
        // ESC [ z: the terminal starts a new line if the current one is not
        // empty, so the prompt does not stick to output without a final
        // "\n" (cat of a file that does not end with one). Like zsh's
        // PROMPT_SP. The folder in bright blue, as most Linux shells do.
        say(1, "\033[z");
        if (tty) say(1, "\033[1;34m");
        say(1, cwd);
        if (tty) say(1, "\033[0m");
        say(1, " $ ");

        // A line from the input; the end of the stream closes the shell
        int k = 0;
        char c;
        int n;
        while ((n = read(0, &c, 1)) == 1 && c != '\n')
            if (k < (int)sizeof(l) - 1) l[k++] = c;
        l[k] = '\0';
        if (n <= 0 && k == 0) return 0;
        run_line(l);
    }
}
