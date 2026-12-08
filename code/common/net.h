#ifndef FLIGHT_NET_H
#define FLIGHT_NET_H

#include "json.h"

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
typedef SOCKET Socket;
typedef HANDLE Thread;
typedef SRWLOCK Mutex;
#define BAD_SOCKET INVALID_SOCKET
#define MUTEX_INIT SRWLOCK_INIT
#else
#include <pthread.h>
typedef int Socket;
typedef pthread_t Thread;
typedef pthread_mutex_t Mutex;
#define BAD_SOCKET (-1)
#define MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
#endif

bool net_start(void);
void net_stop(void);
Socket net_listen(const char *address, const char *port);
Socket net_connect(const char *address, const char *port);
Socket net_accept(Socket listener);
int net_wait_readable(Socket socket, int milliseconds);
enum { NET_ENDPOINT_SIZE = 32 }; /* IPv4 address, colon, port and terminator. */
void net_endpoint(Socket socket, bool peer, char result[NET_ENDPOINT_SIZE]);
void net_shutdown(Socket socket);
void net_close(Socket socket);
bool net_send(Socket socket, const char *data, size_t length);

typedef enum { LINE_READY, LINE_AGAIN, LINE_EOF, LINE_TOO_LONG, LINE_ERROR } LineResult;
typedef struct {
    char chunk[4096];
    size_t start, end;
    Buffer line;
    long long started;
} LineReader;

LineResult net_line(Socket socket, LineReader *reader, int wait_ms);
void net_line_clear(LineReader *reader);

bool thread_start(Thread *thread, void *(*work)(void *), void *argument);
void thread_detach(Thread thread);
void thread_join(Thread thread);
void mutex_lock(Mutex *mutex);
void mutex_unlock(Mutex *mutex);
void sleep_ms(unsigned milliseconds);
long long monotonic_ms(void);

#endif
