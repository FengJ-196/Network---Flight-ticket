#include "mail.h"
#include "timeutil.h"

#include <stdio.h>
#include <stdlib.h>

enum { MAX_ATTEMPTS = 5 };

typedef struct {
    long long id;
    int attempts;
    char recipient[255], booking[65], ticket[65];
} MailJob;

typedef struct {
    Store *store;
    char sender[255];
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

static bool smtp_send(const char *sender, const MailJob *job)
{
    /* The address check permits only shell-safe mailbox characters. Credentials stay in smtp.conf. */
    if (!email_address(sender) || !email_address(job->recipient)) return false;
    char command[720];
#ifdef _WIN32
    const char *curl = "curl.exe";
#else
    const char *curl = "curl";
#endif
    snprintf(command, sizeof(command), "%s --disable --config smtp.conf --silent --show-error "
             "--connect-timeout 8 --max-time 20 --mail-from \"%s\" --mail-rcpt \"%s\" --upload-file -",
             curl, sender, job->recipient);
#ifdef _WIN32
    FILE *pipe = _popen(command, "wb");
#else
    FILE *pipe = popen(command, "w");
#endif
    if (!pipe) return false;
    bool written = fprintf(pipe, "From: %s\r\nTo: %s\r\nSubject: Your flight e-ticket %s\r\n"
                           "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n"
                           "\r\nBooking code: %s\r\nE-ticket code: %s\r\n",
                           sender, job->recipient, job->booking, job->booking, job->ticket) > 0 && fflush(pipe) == 0;
#ifdef _WIN32
    int status = _pclose(pipe);
#else
    int status = pclose(pipe);
#endif
    return written && status == 0;
}

static void *deliver_mail(void *argument)
{
    MailWorker *worker = argument;
    Store *store = worker->store;
    for (;;) {
        MailJob job;
        if (!next_job(store, &job)) {
            sleep_ms(1000);
            continue;
        }
        bool sent = smtp_send(worker->sender, &job);
        char date[TIMESTAMP_SIZE];
        time_format(time_now(), date);
        store_lock(store);
        long long retry_at = time_now() + 30 * job.attempts;
        store_write(store, "UPDATE mail_jobs SET status=CASE WHEN ?='SENT' THEN 'SENT' "
                           "WHEN EXISTS(SELECT 1 FROM bookings WHERE code=mail_jobs.booking AND status='TICKETED') "
                           "THEN 'FAILED' ELSE 'CANCELLED' END, attempts=?,next_attempt=? WHERE id=?",
                    "sitt", sent ? "SENT" : "FAILED", job.attempts, retry_at, job.id);
        store_unlock(store);
        fprintf(stderr, "%s SMTP job=%lld attempt=%d result=%s\n", date, job.id, job.attempts, sent ? "SENT" : "FAILED");
    }
    return NULL;
}

void mail_start(Store *store)
{
    const char *sender = getenv("FLIGHT_SMTP_FROM");
    FILE *config = fopen("smtp.conf", "rb");
    bool configured = config != NULL;
    if (config) fclose(config);
    if (!configured || !email_address(sender)) {
        fputs("SMTP is awaiting smtp.conf and FLIGHT_SMTP_FROM. E-ticket jobs will queue in the database.\n", stderr);
        return;
    }
    store_lock(store);
    bool reset = store_write(store, "UPDATE mail_jobs SET status=CASE WHEN EXISTS(SELECT 1 FROM bookings "
        "WHERE code=mail_jobs.booking AND status='TICKETED') THEN 'QUEUED' ELSE 'CANCELLED' END "
        "WHERE status='SENDING'", "");
    store_unlock(store);
    if (!reset) return;
    static MailWorker worker;
    worker.store = store;
    snprintf(worker.sender, sizeof(worker.sender), "%s", sender);
    Thread thread;
    if (thread_start(&thread, deliver_mail, &worker)) thread_detach(thread);
    else fputs("Could not start the SMTP worker. E-ticket jobs will queue in the database.\n", stderr);
}
