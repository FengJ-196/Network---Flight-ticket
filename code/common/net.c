#include "net.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif

bool net_start(void)
{
#ifdef _WIN32
    WSADATA state;
    return WSAStartup(MAKEWORD(2, 2), &state) == 0;
#else
    return signal(SIGPIPE, SIG_IGN) != SIG_ERR;
#endif
}

void net_stop(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

static void send_timeout(Socket socket)
{
#ifdef _WIN32
    DWORD timeout = 2000;
#else
    struct timeval timeout = {2, 0};
#endif
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));
}

static void close_on_exec(Socket socket)
{
#ifdef _WIN32
    SetHandleInformation((HANDLE)socket, HANDLE_FLAG_INHERIT, 0);
#else
    fcntl(socket, F_SETFD, FD_CLOEXEC);
#endif
}

static Socket open_tcp(const char *address, const char *port, bool listener)
{
    struct addrinfo hints = {0}, *addresses;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICSERV;
    if (getaddrinfo(address, port, &hints, &addresses) != 0) return BAD_SOCKET;
    Socket result = BAD_SOCKET;
    for (struct addrinfo *a = addresses; a; a = a->ai_next) {
        Socket fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd == BAD_SOCKET) continue;
        close_on_exec(fd);
        if (listener) {
            int enabled = 1;
#ifdef _WIN32
            setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&enabled, sizeof(enabled));
#else
            setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
#endif
            if (bind(fd, a->ai_addr, (int)a->ai_addrlen) == 0 && listen(fd, 32) == 0) {
                result = fd;
                break;
            }
        } else if (connect(fd, a->ai_addr, (int)a->ai_addrlen) == 0) {
            result = fd;
            send_timeout(fd);
            break;
        }
        net_close(fd);
    }
    freeaddrinfo(addresses);
    return result;
}

Socket net_listen(const char *address, const char *port) { return open_tcp(address, port, true); }
Socket net_connect(const char *address, const char *port) { return open_tcp(address, port, false); }

Socket net_accept(Socket listener)
{
    Socket client = accept(listener, NULL, NULL);
    if (client != BAD_SOCKET) {
        close_on_exec(client);
        send_timeout(client);
    }
    return client;
}

void net_endpoint(Socket socket, bool peer, char result[NET_ENDPOINT_SIZE])
{
    struct sockaddr_in address = {0};
    socklen_t length = sizeof(address);
    int status = peer ? getpeername(socket, (struct sockaddr *)&address, &length)
                      : getsockname(socket, (struct sockaddr *)&address, &length);
    char host[INET_ADDRSTRLEN];
    if (status == 0 && address.sin_family == AF_INET &&
        inet_ntop(AF_INET, &address.sin_addr, host, sizeof(host)))
        snprintf(result, NET_ENDPOINT_SIZE, "%s:%u", host, (unsigned)ntohs(address.sin_port));
    else strcpy(result, "unknown");
}

void net_shutdown(Socket socket)
{
#ifdef _WIN32
    shutdown(socket, SD_BOTH);
#else
    shutdown(socket, SHUT_RDWR);
#endif
}

void net_close(Socket socket)
{
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

static bool interrupted(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

bool net_send(Socket socket, const char *data, size_t length)
{
    while (length > 0) {
        int written = (int)send(socket, data, (int)length, 0);
        if (written < 0 && interrupted()) continue;
        if (written <= 0) return false;
        data += written;
        length -= (size_t)written;
    }
    return true;
}

int net_wait_readable(Socket socket, int milliseconds)
{
#ifndef _WIN32
    if (socket < 0 || socket >= FD_SETSIZE) return -1;
#endif
    fd_set sockets;
    FD_ZERO(&sockets);
    FD_SET(socket, &sockets);
    struct timeval timeout = {milliseconds / 1000, (milliseconds % 1000) * 1000};
#ifdef _WIN32
    return select(0, &sockets, NULL, NULL, &timeout);
#else
    return select(socket + 1, &sockets, NULL, NULL, &timeout);
#endif
}

LineResult net_line(Socket socket, LineReader *reader, int wait_ms)
{
#ifndef _WIN32
    if (socket >= FD_SETSIZE) return LINE_ERROR;
#endif
    long long deadline = monotonic_ms() + wait_ms;
    for (;;) {
        if (reader->start < reader->end) {
            char *start = reader->chunk + reader->start;
            char *lf = memchr(start, '\n', reader->end - reader->start);
            size_t length = lf ? (size_t)(lf - start) : reader->end - reader->start;
            if (reader->line.length + length > FRAME_MAX) return LINE_TOO_LONG;
            if (!reader->started) reader->started = monotonic_ms();
            buffer_bytes(&reader->line, start, length);
            if (reader->line.failed) return LINE_ERROR;
            reader->start += length + (lf != NULL);
            if (lf) return LINE_READY;
        }
        long long remaining = deadline - monotonic_ms();
        if (remaining <= 0) return LINE_AGAIN;
        int ready = net_wait_readable(socket, (int)remaining);
        if (ready < 0 && interrupted()) continue;
        if (ready < 0) return LINE_ERROR;
        if (ready == 0) return LINE_AGAIN;
        int received = (int)recv(socket, reader->chunk, sizeof(reader->chunk), 0);
        if (received < 0 && interrupted()) continue;
        if (received < 0) return LINE_ERROR;
        if (received == 0) return LINE_EOF;
        reader->start = 0;
        reader->end = (size_t)received;
    }
}

void net_line_clear(LineReader *reader)
{
    reader->line.length = 0;
    if (reader->line.text) reader->line.text[0] = '\0';
    reader->started = 0;
}

#ifdef _WIN32
typedef struct {
    void *(*work)(void *);
    void *argument;
} ThreadStart;

static unsigned __stdcall thread_entry(void *argument)
{
    ThreadStart start = *(ThreadStart *)argument;
    free(argument);
    start.work(start.argument);
    return 0;
}

bool thread_start(Thread *thread, void *(*work)(void *), void *argument)
{
    ThreadStart *start = malloc(sizeof(*start));
    if (!start) return false;
    *start = (ThreadStart){work, argument};
    *thread = (HANDLE)_beginthreadex(NULL, 0, thread_entry, start, 0, NULL);
    if (*thread) return true;
    free(start);
    return false;
}

void thread_detach(Thread thread) { CloseHandle(thread); }
void thread_join(Thread thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); }
void mutex_lock(Mutex *mutex) { AcquireSRWLockExclusive(mutex); }
void mutex_unlock(Mutex *mutex) { ReleaseSRWLockExclusive(mutex); }
void sleep_ms(unsigned milliseconds) { Sleep(milliseconds); }
long long monotonic_ms(void) { return (long long)GetTickCount64(); }
#else
bool thread_start(Thread *thread, void *(*work)(void *), void *argument)
{
    return pthread_create(thread, NULL, work, argument) == 0;
}

void thread_detach(Thread thread) { pthread_detach(thread); }
void thread_join(Thread thread) { pthread_join(thread, NULL); }
void mutex_lock(Mutex *mutex) { pthread_mutex_lock(mutex); }
void mutex_unlock(Mutex *mutex) { pthread_mutex_unlock(mutex); }

void sleep_ms(unsigned milliseconds)
{
    struct timespec delay = {milliseconds / 1000, (long)(milliseconds % 1000) * 1000000L};
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {}
}

long long monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}
#endif
