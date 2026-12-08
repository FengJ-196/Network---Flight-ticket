/* Bootstrap instructions are in code/README.md. Run from the repository root. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "common/sha256.h"
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#define make_dir(path) _mkdir(path)
#define drop_dir _rmdir
#define process_id _getpid
#define OUTPUT "code/build/shared-demo"
#define EXE ".exe"
#define CC "gcc"
#define PLATFORM " -D_WIN32_WINNT=0x0601 -DWIN32_LEAN_AND_MEAN"
#define COMMON_LIBS " -lws2_32 -lbcrypt"
#define SERVER_LIBS " -lwinhttp -lshell32"
#else
#include <unistd.h>
#define make_dir(path) mkdir(path, 0700)
#define drop_dir rmdir
#define process_id getpid
#define OUTPUT "code/build/posix"
#define EXE ""
#define CC "cc"
#define PLATFORM " -D_POSIX_C_SOURCE=200809L"
#define COMMON_LIBS " -pthread -lcrypto"
#define SERVER_LIBS " -lsqlite3 -lcurl"
#endif
#define MIG_DIR "code/db/migrations"
#define COMMON " code/common/airports.c code/common/crypto.c code/common/json.c code/common/net.c code/common/protocol.c code/common/timeutil.c"
#define SERVER " code/server/store.c code/server/mail.c code/server/handlers.c code/server/gmail.c code/server/gmail_http.c"
#define FLAGS " -std=c11 -O2 -Wall -Wextra -Wpedantic -Icode/common -Icode/server"
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))

static int collect_names(char names[][256])
{
    DIR *dir = opendir(MIG_DIR);
    if (!dir) return 0;
    struct dirent *entry;
    int count = 0;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        size_t length = strlen(name);
        if (length < 4 || strcmp(name + length - 4, ".sql")) continue;
        unsigned version;
        if (length < 11 || length >= 256 || name[0] != 'V' ||
            !isdigit((unsigned char)name[1]) || !isdigit((unsigned char)name[2]) ||
            !isdigit((unsigned char)name[3]) || strncmp(name + 4, "__", 2) ||
            strspn(name + 6, "abcdefghijklmnopqrstuvwxyz0123456789_") != length - 10 ||
            sscanf(name + 1, "%3u", &version) != 1 || !version || names[version][0]) {
            fprintf(stderr, "Invalid or duplicate migration: %s\n", name);
            count = 0;
            break;
        }
        strcpy(names[version], name);
        ++count;
    }
    closedir(dir);
    return count;
}

static bool emit_sql(FILE *out, const char *name, int index, char checksum[65])
{
    char path[320];
    snprintf(path, sizeof(path), "%s/%s", MIG_DIR, name);
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    bool ok = fseek(file, 0, SEEK_END) == 0;
    long size = ok ? ftell(file) : -1;
    char *sql = size > 0 ? malloc((size_t)size) : NULL;
    rewind(file);
    ok = sql && fread(sql, 1, (size_t)size, file) == (size_t)size;
    fclose(file);
    size_t length = 0;
    for (long i = 0; ok && i < size; ++i) {
        if (sql[i] == '\r' && i+1 < size && sql[i+1] == '\n') continue;
        if (!sql[i]) { ok = false; break; }
        sql[length++] = sql[i];
    }
    unsigned char digest[32];
    if (ok) ok = sha256_bytes(sql, length, digest);
    if (ok) {
        for (size_t i = 0; i < sizeof(digest); ++i) sprintf(checksum + i*2, "%02x", digest[i]);
        fprintf(out, "static const char sql_%d[] = {", index);
        for (size_t i = 0; i < length; ++i) {
            if (i % 24 == 0) fputc('\n', out);
            fprintf(out, "%u,", (unsigned char)sql[i]);
        }
        fputs("0};\n", out);
    }
    free(sql);
    return ok && !ferror(out);
}

static bool generate_migrations(const char *path)
{
    static char names[1000][256], sums[1000][65];
    int n = collect_names(names);
    FILE *out = fopen(path, "wb");
    if (!out) return false;
    bool ok = n > 0;
    fputs("#include \"migrations.h\"\n", out);
    for (int i = 1; ok && i <= n; ++i) ok = names[i][0] && emit_sql(out, names[i], i, sums[i]);
    fputs("const Migration migrations[] = {\n", out);
    for (int i = 1; ok && i <= n; ++i) fprintf(out, "{\"%s\",\"%s\",sql_%d},\n", names[i], sums[i], i);
    fputs("};\nconst size_t migration_count = sizeof(migrations)/sizeof(migrations[0]);\n", out);
    return fclose(out) == 0 && ok;
}

static bool publish(const char *from, const char *to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(from, to) == 0;
#endif
}

int main(int argc, char **argv)
{
    bool test = argc == 2 && strcmp(argv[1], "test") == 0;
    if (argc != 1 && !test) { fputs("Usage: flight_build [test]\n", stderr); return 2; }
    if ((make_dir("code/build") && errno != EEXIST) || (make_dir(OUTPUT) && errno != EEXIST)) {
        fputs("Run flight_build from the FlightTicket repository root.\n", stderr);
        return 1;
    }
    /* Commands below contain only fixed project paths and our numeric process ID. */
    char stage[96], generated[128], binary[160], command[2048];
    snprintf(stage, sizeof(stage), "code/build/stage-%ld", (long)process_id());
    if (make_dir(stage)) { perror(stage); return 1; }
    snprintf(generated, sizeof(generated), "%s/migrations.c", stage);
    bool ok = generate_migrations(generated);
    if (!ok) fputs("Could not embed SQL. Verify migration names, versions and contents.\n", stderr);
    const char *targets[] = {"flight_server", "flight_client", "flight_tests"};
    for (size_t i = 0; ok && i < (test ? COUNT(targets) : 2); ++i) {
        const char *sources = i == 0 ? "code/server/main.c" SERVER :
            i == 1 ? "code/client/main.c code/client/forms.c code/client/input.c" :
            "-DGMAIL_AUTH_TIMEOUT_MS=6000 code/tests/runner.c code/tests/demo.c code/tests/migrations.c "
            "code/tests/gmail.c code/server/gmail.c code/server/store.c code/server/mail.c";
        snprintf(binary, sizeof(binary), "%s/%s%s", stage, targets[i], EXE);
        snprintf(command, sizeof(command), CC FLAGS PLATFORM " %s " COMMON " %s -o %s " COMMON_LIBS " %s",
                 sources, i == 1 ? "" : generated, binary, i == 1 ? "" : SERVER_LIBS);
        printf("Building %s\n", targets[i]);
        fflush(stdout);
        ok = system(command) == 0;
    }
    if (test && ok) {
        snprintf(command, sizeof(command), "%s/flight_tests%s %s", stage, EXE, stage);
#ifdef _WIN32
        for (char *p = command; *p && *p != ' '; ++p) if (*p == '/') *p = '\\';
#endif
        ok = system(command) == 0;
    }
    for (size_t i = 0; ok && i < 2; ++i) {
        char destination[160];
        snprintf(binary, sizeof(binary), "%s/%s%s", stage, targets[i], EXE);
        snprintf(destination, sizeof(destination), OUTPUT "/%s%s", targets[i], EXE);
        ok = publish(binary, destination);
        if (!ok) fprintf(stderr, "Could not replace %s. Close any running copy and retry.\n", destination);
    }
    for (size_t i = 0; i < COUNT(targets); ++i) {
        snprintf(binary, sizeof(binary), "%s/%s%s", stage, targets[i], EXE);
        remove(binary);
    }
    remove(generated);
    drop_dir(stage);
    return ok ? 0 : 1;
}
