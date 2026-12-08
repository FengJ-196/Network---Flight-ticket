#include "mail.h"
#include "timeutil.h"
#include "gmail.h"

#include <stdio.h>

enum { MAX_ATTEMPTS = 5 };

typedef struct {
    long long id;
    int attempts;
    char recipient[255], ticket_code[65];
} MailJob;

static bool next_job(Store *store, MailJob *job)
{
    store_lock(store);
    Statement *row = store_query(store, "SELECT id,recipient,ticket_code,attempts FROM mail_jobs "
        "WHERE status IN ('QUEUED','FAILED') AND attempts<? AND next_attempt<=? ORDER BY id LIMIT 1",
        "it", MAX_ATTEMPTS, time_now());
    bool found = store_row(store, row);
    if (found) {
        job->id = store_int(row, 0);
        snprintf(job->recipient, sizeof(job->recipient), "%s", store_text(row, 1));
        snprintf(job->ticket_code, sizeof(job->ticket_code), "%s", store_text(row, 2));
        job->attempts = (int)store_int(row, 3) + 1;
    }
    store_end(store, row);
    if (found) found = store_write(store, "UPDATE mail_jobs SET status='SENDING' WHERE id=?", "t", job->id);
    store_unlock(store);
    return found;
}

static void *deliver_mail(void *argument)
{
    Store *store = argument;
    while (!gmail_configured()) sleep_ms(1000);
    for (;;) {
        MailJob job;
        if (!next_job(store, &job)) {
            sleep_ms(1000);
            continue;
        }
        Delivery result = gmail_send(job.recipient, job.ticket_code);
        const char *status = result == MAIL_SENT ? "SENT" : result == MAIL_RETRY ? "FAILED" : "QUEUED";
        int attempts = job.attempts - (result == MAIL_AUTH_NEEDED);
        long long retry_at = result == MAIL_RETRY ? time_now() + 30 * attempts : 0;
        char date[TIMESTAMP_SIZE];
        time_format(time_now(), date);
        store_lock(store);
        store_write(store, "UPDATE mail_jobs SET status=CASE WHEN ?='SENT' THEN 'SENT' "
                           "WHEN EXISTS(SELECT 1 FROM tickets WHERE code=mail_jobs.ticket_code AND status='TICKETED') "
                           "THEN ? ELSE 'CANCELLED' END, attempts=?,next_attempt=? WHERE id=?",
                    "ssitt", status, status, attempts, retry_at, job.id);
        store_unlock(store);
        fprintf(stderr, "%s Gmail job=%lld attempts=%d result=%s\n", date, job.id, attempts, status);
        if (result == MAIL_AUTH_NEEDED) {
            fputs("Gmail delivery paused. Check Gmail OAuth authorization, then restart the server.\n", stderr);
            return NULL;
        }
    }
}

void mail_start(Store *store)
{
    if (!gmail_configured()) {
        fputs("Gmail OAuth is awaiting authorization. E-ticket jobs will queue in the database.\n", stderr);
    }
    store_lock(store);
    bool reset = store_write(store, "UPDATE mail_jobs SET status=CASE WHEN EXISTS(SELECT 1 FROM tickets "
        "WHERE code=mail_jobs.ticket_code AND status='TICKETED') THEN 'QUEUED' ELSE 'CANCELLED' END "
        "WHERE status='SENDING'", "");
    store_unlock(store);
    if (!reset) return;
    Thread thread;
    if (thread_start(&thread, deliver_mail, store)) thread_detach(thread);
    else {
        fputs("Could not start the Gmail worker. E-ticket jobs will queue in the database.\n", stderr);
    }
}
