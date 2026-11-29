#include "mail.h"
#include "timeutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <wchar.h>
#else
#include <sys/wait.h>
#endif

enum { MAX_ATTEMPTS = 5 };
typedef enum { MAIL_SENT, MAIL_RETRY, MAIL_AUTH_NEEDED } Delivery;

typedef struct {
    long long id;
    int attempts;
    char recipient[255], booking[65], ticket[65];
} MailJob;

typedef struct {
    Store *store;
    Buffer command;
} MailWorker;

static bool next_job(Store *store, MailJob *job)
{
    store_lock(store);
    Statement *row = store_query(store, "SELECT id,recipient,booking,ticket,attempts FROM mail_jobs "
        "WHERE status IN ('QUEUED','FAILED') AND attempts<? AND next_attempt<=? ORDER BY id LIMIT 1",
        "it", MAX_ATTEMPTS, time_now());
    bool found = store_row(store, row);
    if (found) {
        job->id = store_int(row, 0);
        snprintf(job->recipient, sizeof(job->recipient), "%s", store_text(row, 1));
        snprintf(job->booking, sizeof(job->booking), "%s", store_text(row, 2));
        snprintf(job->ticket, sizeof(job->ticket), "%s", store_text(row, 3));
        job->attempts = (int)store_int(row, 4) + 1;
    }
    store_end(store, row);
    if (found) found = store_write(store, "UPDATE mail_jobs SET status='SENDING' WHERE id=?", "t", job->id);
    store_unlock(store);
    return found;
}

static bool readable(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    fclose(file);
    return true;
}

static bool have_authorization(void)
{
#ifdef _WIN32
    const wchar_t *profile = _wgetenv(L"FLIGHT_GMAIL_PROFILE");
    wchar_t *default_path = NULL;
    if (!profile || !*profile) {
        const wchar_t *directory = _wgetenv(L"LOCALAPPDATA");
        const wchar_t *suffix = L"/FlightTicket/gmail-oauth.json";
        if (!directory || !*directory) {
            directory = _wgetenv(L"USERPROFILE");
            suffix = L"/AppData/Local/FlightTicket/gmail-oauth.json";
        }
        if (!directory || !*directory) return false;
        size_t length = wcslen(directory) + wcslen(suffix) + 1;
        default_path = malloc(length * sizeof(*default_path));
        if (!default_path) return false;
        swprintf(default_path, length, L"%ls%ls", directory, suffix);
        profile = default_path;
    }
    FILE *file = _wfopen(profile, L"rb");
    free(default_path);
    if (!file) return false;
    fclose(file);
    return true;
#else
    const char *profile = getenv("FLIGHT_GMAIL_PROFILE");
    if (profile && *profile) return readable(profile);
    const char *directory = getenv("XDG_CONFIG_HOME");
    const char *suffix = "/FlightTicket/gmail-oauth.json";
    if (!directory || !*directory) {
        directory = getenv("HOME");
        suffix = "/.config/FlightTicket/gmail-oauth.json";
    }
    if (!directory || !*directory) return false;
    Buffer path = {0};
    buffer_format(&path, "%s%s", directory, suffix);
    bool configured = !path.failed && readable(path.text);
    buffer_free(&path);
    return configured;
#endif
}

static bool mail_command(Buffer *command)
{
    /* Only the build's script path reaches the shell. Ticket data goes through stdin. */
    const char *script = FLIGHT_GMAIL_SCRIPT;
    if (strpbrk(script, "\r\n")) return false;
#ifdef _WIN32
    if (strpbrk(script, "\"%!")) return false;
    buffer_format(command, "node.exe \"%s\" send", script);
#else
    buffer_add(command, "node '");
    for (const char *p = script; *p; ++p) {
        if (*p == '\'') buffer_add(command, "'\\''");
        else buffer_bytes(command, p, 1);
    }
    buffer_add(command, "' send");
#endif
    return !command->failed;
}

static Delivery gmail_send(const Buffer *command, const MailJob *job)
{
    Buffer payload = {0};
    buffer_add(&payload, "{\"recipient\":");
    buffer_string(&payload, job->recipient);
    buffer_add(&payload, ",\"booking\":");
    buffer_string(&payload, job->booking);
    buffer_add(&payload, ",\"ticket\":");
    buffer_string(&payload, job->ticket);
    buffer_add(&payload, "}");
    if (payload.failed) {
        buffer_free(&payload);
        return MAIL_RETRY;
    }
#ifdef _WIN32
    FILE *pipe = _popen(command->text, "wb");
#else
    FILE *pipe = popen(command->text, "w");
#endif
    if (!pipe) {
        buffer_free(&payload);
        return MAIL_RETRY;
    }
    bool written = fwrite(payload.text, 1, payload.length, pipe) == payload.length && fflush(pipe) == 0;
    buffer_free(&payload);
#ifdef _WIN32
    int status = _pclose(pipe);
#else
    int status = pclose(pipe);
    if (status != -1 && WIFEXITED(status)) status = WEXITSTATUS(status);
    else status = -1;
#endif
    if (status == 2 || status == 127 || status == 9009) return MAIL_AUTH_NEEDED;
    return written && status == 0 ? MAIL_SENT : MAIL_RETRY;
}

static void *deliver_mail(void *argument)
{
    MailWorker *worker = argument;
    Store *store = worker->store;
    while (!have_authorization()) sleep_ms(1000);
    for (;;) {
        MailJob job;
        if (!next_job(store, &job)) {
            sleep_ms(1000);
            continue;
        }
        Delivery result = gmail_send(&worker->command, &job);
        const char *status = result == MAIL_SENT ? "SENT" : result == MAIL_RETRY ? "FAILED" : "QUEUED";
        int attempts = job.attempts - (result == MAIL_AUTH_NEEDED);
        long long retry_at = result == MAIL_RETRY ? time_now() + 30 * attempts : 0;
        char date[TIMESTAMP_SIZE];
        time_format(time_now(), date);
        store_lock(store);
        store_write(store, "UPDATE mail_jobs SET status=CASE WHEN ?='SENT' THEN 'SENT' "
                           "WHEN EXISTS(SELECT 1 FROM bookings WHERE code=mail_jobs.booking AND status='TICKETED') "
                           "THEN ? ELSE 'CANCELLED' END, attempts=?,next_attempt=? WHERE id=?",
                    "ssitt", status, status, attempts, retry_at, job.id);
        store_unlock(store);
        fprintf(stderr, "%s Gmail job=%lld attempts=%d result=%s\n", date, job.id, attempts, status);
        if (result == MAIL_AUTH_NEEDED) {
            fputs("Gmail delivery paused. Check Node.js and OAuth authorization, then restart the server.\n", stderr);
            buffer_free(&worker->command);
            return NULL;
        }
    }
}

void mail_start(Store *store)
{
    if (!have_authorization()) {
        fputs("Gmail OAuth is awaiting authorization. E-ticket jobs will queue in the database.\n", stderr);
    }
    static MailWorker worker;
    worker.store = store;
    if (!readable(FLIGHT_GMAIL_SCRIPT) || !mail_command(&worker.command)) {
        fputs("Could not load the Gmail helper. E-ticket jobs will queue in the database.\n", stderr);
        buffer_free(&worker.command);
        return;
    }
    store_lock(store);
    bool reset = store_write(store, "UPDATE mail_jobs SET status=CASE WHEN EXISTS(SELECT 1 FROM bookings "
        "WHERE code=mail_jobs.booking AND status='TICKETED') THEN 'QUEUED' ELSE 'CANCELLED' END "
        "WHERE status='SENDING'", "");
    store_unlock(store);
    if (!reset) {
        buffer_free(&worker.command);
        return;
    }
    Thread thread;
    if (thread_start(&thread, deliver_mail, &worker)) thread_detach(thread);
    else {
        fputs("Could not start the Gmail worker. E-ticket jobs will queue in the database.\n", stderr);
        buffer_free(&worker.command);
    }
}
