#include "test.h"
#include "sqlite_port.h"
#include "gmail.h"
#include "mail.h"
#include "crypto.h"
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define getcwd _getcwd
#define chdir _chdir
#define new_dir(p) _mkdir(p)
#define drop_dir _rmdir
#define EXE ".exe"
#else
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#define new_dir(p) mkdir(p, 0700)
#define drop_dir rmdir
#define EXE ""
#endif
char source_dir[PATH_CAP], server_path[PATH_CAP], client_path[PATH_CAP], self_path[PATH_CAP], port[8];
Child server_child;
static Database *database;
static char root[PATH_CAP], workspace[PATH_CAP];
static bool passed;

void fail(const char *file, int line, const char *what)
{
    fprintf(stderr, "%s:%d: check failed: %s\n", file, line, what);
    exit(1);
}
void format(char *out, size_t capacity, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(out, capacity, fmt, args);
    va_end(args);
    CHECK(n >= 0 && (size_t)n < capacity);
}
void env(const char *name, const char *value)
{
#ifdef _WIN32
    CHECK(_putenv_s(name, value) == 0);
#else
    CHECK((*value ? setenv(name, value, 1) : unsetenv(name)) == 0);
#endif
}
Buffer read_text(const char *name)
{
    Buffer out = {0};
    FILE *f = fopen(name, "r");
    CHECK(f);
    char block[4096];
    size_t n;
    while ((n = fread(block, 1, sizeof(block), f))) buffer_bytes(&out, block, n);
    CHECK(!ferror(f) && !out.failed);
    fclose(f);
    if (!out.text) buffer_add(&out, "");
    return out;
}
void write_text(const char *name, const char *text)
{
    FILE *f = fopen(name, "wb");
    CHECK(f);
    CHECK(fwrite(text, 1, strlen(text), f) == strlen(text));
    CHECK(!fclose(f));
}
Child launch(const char *const args[], const char *input, const char *out, const char *err)
{
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    STARTUPINFOA si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = CreateFileA(input ? input : "NUL", GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, NULL);
    si.hStdOutput = CreateFileA(out, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, 0, NULL);
    si.hStdError = CreateFileA(err, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, 0, NULL);
    CHECK(si.hStdInput != INVALID_HANDLE_VALUE && si.hStdOutput != INVALID_HANDLE_VALUE && si.hStdError != INVALID_HANDLE_VALUE);
    Buffer cmd = {0};
    for (size_t i = 0; args[i]; ++i) {
        CHECK(!strchr(args[i], '"'));
        buffer_format(&cmd, "%s\"%s\"", i ? " " : "", args[i]);
    }
    PROCESS_INFORMATION pi;
    BOOL ok = !cmd.failed && CreateProcessA(args[0], cmd.text, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(si.hStdInput); CloseHandle(si.hStdOutput); CloseHandle(si.hStdError);
    buffer_free(&cmd);
    CHECK(ok);
    CloseHandle(pi.hThread);
    return pi.hProcess;
#else
    fflush(NULL);
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        if (!freopen(input ? input : "/dev/null", "r", stdin) || !freopen(out, "w", stdout) || !freopen(err, "w", stderr)) _exit(126);
        execv(args[0], (char *const *)args);
        _exit(127);
    }
    return child;
#endif
}
void terminate(Child child)
{
#ifdef _WIN32
    TerminateProcess(child, 1);
    WaitForSingleObject(child, 5000);
    CloseHandle(child);
#else
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
#endif
}
int finish(Child child, unsigned timeout)
{
#ifdef _WIN32
    DWORD status;
    if (WaitForSingleObject(child, timeout) == WAIT_OBJECT_0 && GetExitCodeProcess(child, &status)) {
        CloseHandle(child);
        return (int)status;
    }
#else
    long long end = monotonic_ms() + timeout;
    while (monotonic_ms() < end) {
        int status;
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child) return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
        if (result < 0 && errno != EINTR) break;
        sleep_ms(10);
    }
#endif
    terminate(child);
    CHECK(!"child timed out");
    return 1;
}
void stop_server(void)
{
    if (server_child) terminate(server_child);
    server_child = 0;
}
void start_server(void)
{
    Socket listener = net_listen("127.0.0.1", "0");
    CHECK(listener != BAD_SOCKET);
    char endpoint[NET_ENDPOINT_SIZE];
    net_endpoint(listener, false, endpoint);
    net_close(listener);
    CHECK(strchr(endpoint, ':'));
    format(port, sizeof(port), "%s", strchr(endpoint, ':')+1);
    const char *args[] = {server_path, "127.0.0.1", port, "test.db", NULL};
    remove("server.out");
    server_child = launch(args, NULL, "server.out", "server.err");
    long long end = monotonic_ms()+15000;
    do {
        FILE *log = fopen("server.out", "r");
        if (log) {
            char line[256];
            bool ready = fgets(line, sizeof(line), log) && strstr(line, "Flight server listening");
            fclose(log);
            if (ready) return;
        }
        sleep_ms(25);
    } while (monotonic_ms() < end);
    CHECK(!"server failed to listen");
}
void db_open(const char *path)
{
    CHECK(!database && sqlite3_open_v2(path, &database, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK);
    CHECK(sqlite3_busy_timeout(database, 5000) == SQLITE_OK);
}
void db_close(void)
{
    if (database) CHECK(sqlite3_close(database) == SQLITE_OK);
    database = NULL;
}
void sql(const char *command)
{
    if (sqlite3_exec(database, command, NULL, NULL, NULL) != SQLITE_OK)
        fail(__FILE__, __LINE__, sqlite3_errmsg(database));
}
void sqlf(const char *fmt, ...)
{
    char command[8192];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(command, sizeof(command), fmt, args);
    va_end(args);
    CHECK(n > 0 && (size_t)n < sizeof(command));
    sql(command);
}
void expect_sql(const char *query, const char *value)
{
    Statement *s = NULL;
    if (sqlite3_prepare_v2(database, query, -1, &s, NULL) != SQLITE_OK) {
        fprintf(stderr, "%s\n", sqlite3_errmsg(database));
        fail(__FILE__, __LINE__, query);
    }
    int rc = sqlite3_step(s);
    if (value) {
        const unsigned char *actual = rc == SQLITE_ROW ? sqlite3_column_text(s, 0) : NULL;
        if (!actual || strcmp((const char *)actual, value)) {
            fprintf(stderr, "Expected %s, got %s\n", value, actual ? (const char *)actual : "(no value)");
            fail(__FILE__, __LINE__, query);
        }
        rc = sqlite3_step(s);
    }
    CHECK(rc == SQLITE_DONE);
    sqlite3_finalize(s);
}
static void cleanup(void)
{
    stop_server();
    if (!passed) { fprintf(stderr, "Test files retained in %s\n", workspace); return; }
    DIR *dir = opendir(".");
    CHECK(dir);
    struct dirent *e;
    while ((e = readdir(dir))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) remove(e->d_name);
    closedir(dir);
    chdir(root);
    drop_dir(workspace);
}
int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--mail-worker")) {
        Store store = {0};
        if (!store_open(&store, "test.db")) return 1;
        mail_start(&store);
        for (;;) sleep_ms(1000);
    }
    if (argc >= 2 && !strncmp(argv[1], "--gmail-", 8)) return gmail_command(argc, argv);
    CHECK(argc == 2 && getcwd(root, sizeof(root)));
    format(source_dir, sizeof(source_dir), "%s/code", root);
    format(self_path, sizeof(self_path), "%s/%s", root, argv[0]);
#ifdef _WIN32
    CHECK(_fullpath(self_path, argv[0], sizeof(self_path)));
#endif
    format(server_path, sizeof(server_path), "%s/%s/flight_server" EXE, root, argv[1]);
    format(client_path, sizeof(client_path), "%s/%s/flight_client" EXE, root, argv[1]);
    char hex[17];
    CHECK(random_hex(hex, 8));
    format(workspace, sizeof(workspace), "%s/build/test-%s", source_dir, hex);
    CHECK(!new_dir(workspace) && !chdir(workspace));
    atexit(cleanup);
    env("FLIGHT_GMAIL_PROFILE", "unused-profile.json");
    env("FLIGHT_ADMIN_PASSWORD", "");
    CHECK(net_start());
#ifdef _WIN32
    CHECK(load_sqlite());
#endif
    run_migrations();
    run_demo();
    run_gmail();
    net_stop();
    passed = true;
    puts("All offline C tests passed.");
    return 0;
}
