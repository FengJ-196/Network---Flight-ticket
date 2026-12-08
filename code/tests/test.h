#ifndef FLIGHT_TEST_H
#define FLIGHT_TEST_H
#include "net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#define PATH_CAP 4096
#ifdef _WIN32
typedef HANDLE Child;
#else
#include <sys/types.h>
typedef pid_t Child;
#endif
extern char source_dir[PATH_CAP], server_path[PATH_CAP], client_path[PATH_CAP], self_path[PATH_CAP], port[8];
extern Child server_child;
void fail(const char *file, int line, const char *what);
#define CHECK(x) do { if (!(x)) fail(__FILE__, __LINE__, #x); } while (0)
void format(char *out, size_t capacity, const char *fmt, ...);
void env(const char *name, const char *value);
void write_text(const char *name, const char *text);
Buffer read_text(const char *name);
Child launch(const char *const args[], const char *input, const char *out, const char *err);
int finish(Child child, unsigned timeout);
void terminate(Child child);
void start_server(void);
void stop_server(void);
void db_open(const char *path);
void db_close(void);
void sql(const char *command);
void sqlf(const char *fmt, ...);
void expect_sql(const char *query, const char *value);
void run_demo(void);
void run_migrations(void);
void run_gmail(void);
#endif
