#include "forms.h"
#include "crypto.h"
#include "demo.h"
#include "input.h"
#include "timeutil.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static InputResult last_input;

static bool read_input(const char *label, char *value, size_t capacity)
{
    last_input = input_text(label, value, capacity);
    return last_input == INPUT_OK;
}

static bool read_count(const char *prompt, int min, int max, int *result)
{
    char answer[32], *end;
    while (read_input(prompt, answer, sizeof(answer))) {
        errno = 0;
        long count = strtol(answer, &end, 10);
        if (!errno && end != answer && !*end && count >= min && count <= max) {
            *result = (int)count;
            return true;
        }
        fprintf(stderr, "Enter a whole number from %d to %d.\n", min, max);
    }
    return false;
}

typedef struct { const char *label, *value; } Choice;
#define COUNT_OF(items) (sizeof(items) / sizeof((items)[0]))

static const Choice seats[] = {{"Economy", "ECONOMY"}, {"Business", "BUSINESS"},
                               {"Premium Economy", "PREMIUM_ECONOMY"}};
static const Choice statuses[] = {{"All tickets", ""}, {"Ticketed", "TICKETED"},
                                  {"Cancelled by customer", "CANCELLED"}, {"Flight cancelled", "FLIGHT_CANCELLED"}};
static const Choice updates[] = {{"Delay", "DELAY"}, {"Reschedule", "RESCHEDULE"}, {"Cancel flight", "CANCEL"}};
static const Choice yes_no[] = {{"Yes", "y"}, {"No", "n"}};

static bool same_choice(const char *left, const char *right)
{
    while (*left && tolower((unsigned char)*left) == tolower((unsigned char)*right)) {
        ++left;
        ++right;
    }
    return !*left && !*right;
}

/* The default is a displayed option number, or zero when a selection is required. */
static const Choice *read_choice(const char *label, const Choice *choices, size_t count, size_t default_number)
{
    printf("\n%s\n", label);
    for (size_t i = 0; i < count; ++i) printf("  %zu. %s\n", i + 1, choices[i].label);
    if (default_number) printf("Press Enter for %s.\n", choices[default_number - 1].label);
    for (;;) {
        char answer[80];
        if (!read_input("Your input: ", answer, sizeof(answer))) return NULL;
        char *start = answer, *end = answer + strlen(answer);
        while (start < end && isspace((unsigned char)*start)) ++start;
        while (end > start && isspace((unsigned char)end[-1])) --end;
        *end = '\0';
        if (*start) {
            long number = strtol(start, &end, 10);
            if (!*end && number >= 1 && (unsigned long)number <= count) return &choices[number - 1];
            for (size_t i = 0; i < count; ++i)
                if (same_choice(start, choices[i].label) || same_choice(start, choices[i].value)) return &choices[i];
        } else if (default_number) return &choices[default_number - 1];
        fprintf(stderr, "Choose a number from 1 to %zu.\n", count);
    }
}

static bool confirm(const char *label)
{
    return read_choice(label, yes_no, COUNT_OF(yes_no), 2) == &yes_no[0];
}

static bool ask(Buffer *object, const char *key, const char *prompt, bool optional)
{
    char answer[512];
    while (read_input(prompt, answer, sizeof(answer))) {
        if (*answer) {
            buffer_string_member(object, key, answer);
            return !object->failed;
        }
        if (optional) return true;
        fputs("A value is required.\n", stderr);
    }
    return false;
}

static bool choose_member(Buffer *object, const char *key, const char *label,
                          const Choice *choices, size_t count, size_t default_number)
{
    const Choice *choice = read_choice(label, choices, count, default_number);
    if (!choice) return false;
    if (*choice->value) buffer_string_member(object, key, choice->value);
    return !object->failed;
}

static bool ask_class(Buffer *object)
{
    return choose_member(object, "seatClass", "Cabin class (availability varies by flight):", seats, COUNT_OF(seats), 1);
}

static bool read_reference(const char *prompt, Suggestions choices, char value[65])
{
    size_t total = choices.count;
    if (total) {
        printf("\n%s\n", prompt);
        for (size_t i = 0; i < total; ++i) {
            const Suggestion *item = &choices.items[i];
            printf("  %zu. %s  %s\n", i + 1, item->id, item->description);
        }
        puts("Choose a number or enter a code.");
    }
    while (read_input(total ? "Your input: " : prompt, value, 65)) {
        if (!*value) { fputs("A value is required.\n", stderr); continue; }
        if (total && value[0] == '=' && value[1] && strspn(value + 1, "0123456789") == strlen(value + 1)) {
            memmove(value, value + 1, strlen(value));
            return true;
        }
        if (total && *value && strspn(value, "0123456789") == strlen(value)) {
            unsigned long n = strtoul(value, NULL, 10);
            if (!n || n > total) {
                fprintf(stderr, "Choose a number from 1 to %zu, or type a code.\n", total);
                continue;
            }
            strcpy(value, choices.items[n - 1].id);
        }
        return true;
    }
    return false;
}

static bool reference_member(Buffer *object, const char *key, const char *prompt,
                             Suggestions choices)
{
    char value[65];
    if (!read_reference(prompt, choices, value)) return false;
    buffer_string_member(object, key, value);
    return !object->failed;
}

static bool ask_airport(Buffer *object, const char *key, const char *prompt, const char *exclude, char code[65])
{
    Suggestion airports[AIRPORT_COUNT];
    Suggestions choices = {airports, 0};
    for (size_t i = 0; i < AIRPORT_COUNT; ++i) {
        if (exclude && !strcmp(exclude, vietnam_airports[i].code)) continue;
        Suggestion *item = &airports[choices.count++];
        strcpy(item->id, vietnam_airports[i].code);
        strcpy(item->description, vietnam_airports[i].name);
    }
    while (read_reference(prompt, choices, code)) {
        for (char *p = code; *p; ++p) *p = (char)toupper((unsigned char)*p);
        if (strlen(code) == 3 && strspn(code, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 3 &&
            (!exclude || strcmp(code, exclude))) {
            buffer_string_member(object, key, code);
            return !object->failed;
        }
        fputs("Enter a three-letter airport code. Origin and destination must differ.\n", stderr);
    }
    return false;
}

static bool ask_password(Buffer *object)
{
    for (;;) {
        Buffer password = {0};
        last_input = input_line("Password: ", true, &password);
        bool valid = last_input == INPUT_OK && !password.failed && password_has_text(password.text);
        if (valid) buffer_string_member(object, "password", password.text);
        buffer_free(&password);
        if (last_input != INPUT_OK) return false;
        if (valid) return !object->failed;
        fputs("Enter a password with at least one non-whitespace character within the input limit.\n", stderr);
    }
}

void show_demo_hint(void)
{
    char example[TIMESTAMP_SIZE];
    time_format(time_now() + DAY_SECONDS, example);
    example[10] = '\0';
    const char *date = strcmp(example, DEMO_EXAMPLE_DATE) <= 0 ? DEMO_EXAMPLE_DATE : example;
    if (strcmp(date, DEMO_END) > 0) {
        puts("The bundled timetable ends on " DEMO_END ". Search a future departure added by a newer migration.");
        return;
    }
    printf("Demo: HAN to SGN, %s, one passenger, Economy. Flight IDs: "
           "HAN-SGN-AM-%s and HAN-SGN-PM-%s.\n", date, date, date);
}

typedef struct {
    char origin[65];
    int count;
    const Choice *update;
} Form;

static bool search_step(Buffer *body, Form *form, int step)
{
    char destination[65];
    switch (step) {
    case 0: return ask_airport(body, "origin", "Origin airport:", NULL, form->origin);
    case 1: return ask_airport(body, "destination", "Destination airport:", form->origin, destination);
    case 2: return ask(body, "departDate", "Departure date (YYYY-MM-DD): ", false);
    case 3:
        if (!read_count("Passengers: ", 1, 1000, &form->count)) return false;
        buffer_member(body, "passengers");
        buffer_format(body, "%d", form->count);
        return true;
    default: return ask_class(body);
    }
}

static bool ask_dob(Buffer *body)
{
    char value[32];
    while (read_input("Date of birth (YYYY-MM-DD): ", value, sizeof(value))) {
        if (time_birth_date(value)) {
            buffer_string_member(body, "dob", value);
            return true;
        }
        puts("Enter a real date from 1900 through today in YYYY-MM-DD format (for example 2000-02-29).");
    }
    return false;
}

static bool book_step(Buffer *body, const RecentResults *recent, Form *form, int step)
{
    switch (step) {
    case 0: return reference_member(body, "outboundFlightId", "Flight ID: ", recent->outbound);
    case 1: return ask_class(body);
    case 2:
        if (!read_count("Passengers [1-9]: ", 1, 9, &form->count)) return false;
        buffer_member(body, "passengers");
        buffer_add(body, "[");
        return true;
    }
    int passenger = (step - 3) / 3;
    switch ((step - 3) % 3) {
    case 0:
        printf("Passenger %d of %d\n", passenger + 1, form->count);
        buffer_add(body, passenger ? ",{" : "{");
        return ask(body, "fullName", "Full name: ", false);
    case 1: return ask_dob(body);
    default:
        if (!ask(body, "idNumber", "Identity number: ", false)) return false;
        buffer_add(body, passenger + 1 == form->count ? "}]" : "}");
        return true;
    }
}

static bool update_step(Buffer *body, const RecentResults *recent, Form *form, int step, int *last)
{
    if (step == 0) return reference_member(body, "flightId", "Flight ID: ", recent->outbound);
    if (step == 1) {
        form->update = read_choice("Flight update:", updates, COUNT_OF(updates), 0);
        if (!form->update) return false;
        buffer_string_member(body, "action", form->update->value);
        *last = form->update == &updates[0] ? 4 : form->update == &updates[1] ? 5 : 3;
        return true;
    }
    if (step == *last) return confirm("Apply flight update?");
    if (step == *last - 1) return ask(body, "reason", "Reason (optional): ", true);
    if (form->update == &updates[0]) {
        int delay;
        if (!read_count("Delay in minutes: ", 1, 10080, &delay)) return false;
        buffer_member(body, "delayMinutes");
        buffer_format(body, "%d", delay);
        return true;
    }
    if (step == 2) return ask(body, "newDepartAt", "Departure (YYYY-MM-DDTHH:MM:SS+07:00): ", false);
    return ask(body, "newArriveAt", "Arrival (YYYY-MM-DDTHH:MM:SS+07:00): ", false);
}

bool fill_request(Action action, Buffer *body, const RecentResults *recent)
{
    if (action == LOGOUT || action == INBOX) return true;
    if (action == SEARCH) puts("Demo routes connect through Hanoi (HAN) or Ho Chi Minh City (SGN).");
    if (action == SEARCH || (action == BOOK && !recent->outbound.count)) show_demo_hint();
    if (action == BOOK) puts("Submitting the last passenger's identity number purchases the tickets using your balance.");
    if ((action == PRINT || action == CHANGE || action == CANCEL) && !recent->tickets.count)
        puts("Choose My tickets to find your ticket code (T-...).");

    Form form = {0};
    /* The longest form has three booking fields and three fields for each of nine passengers. */
    size_t offsets[3 + 9 * 3];
    int step = 0, last = 0;
    while (step <= last && !body->failed) {
        offsets[step] = body->length;
        last_input = INPUT_OK;
        bool ok = false;
        switch (action) {
        case REGISTER: case LOGIN:
            last = action == REGISTER ? 2 : 1;
            if (step == 0) ok = ask(body, "username", "Username: ", false);
            else if (step == 1) ok = ask_password(body);
            else ok = ask(body, "email", "Email for your e-ticket: ", false);
            break;
        case SEARCH:
            last = 4;
            ok = search_step(body, &form, step);
            break;
        case BOOK:
            ok = book_step(body, recent, &form, step);
            last = 2 + form.count * 3;
            break;
        case LIST:
            ok = choose_member(body, "status", "Ticket status:", statuses, COUNT_OF(statuses), 1);
            break;
        case UPDATE:
            if (step == 0) last = 1;
            ok = update_step(body, recent, &form, step, &last);
            break;
        case GET: case PRINT: case CANCEL: case CHANGE:
            last = action == CHANGE ? 2 : action == CANCEL ? 1 : 0;
            if (step == 0) ok = reference_member(body, "ticketCode", "Ticket code (T-...): ", recent->tickets);
            else if (action == CANCEL) ok = confirm("Cancel this ticket?");
            else if (step == 1) {
                buffer_string_member(body, "legType", "OUTBOUND");
                ok = reference_member(body, "newFlightId", "Replacement flight ID: ", recent->outbound);
            }
            else ok = confirm("Confirm the flight change?");
            break;
        default: return false;
        }
        if (ok) { ++step; continue; }
        if (last_input != INPUT_BACK || step == 0) return false;
        --step;
        body->length = offsets[step];
        body->text[body->length] = '\0';
    }
    return !body->failed;
}
